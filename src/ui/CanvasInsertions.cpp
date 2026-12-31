#include "CanvasWidget.h"
#include "CanvasWidgetInternal.h"
#include "core/ShapeProtocols.h"
#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/GeometryEngine.h"
#include "engine/MathRenderEngine.h"
#include "engine/PageLayers.h"
#include "engine/PdfEngine.h"
#include "engine/SealLibrary.h"
#include "engine/StickerLibrary.h"
#include "engine/TextEngine.h"

#include <QBuffer>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QPainter>
#include <QSaveFile>
#include <QSizeF>

#include <algorithm>
#include <cmath>

namespace finily {
namespace {

constexpr auto objectMimeType = "application/x-finily-objects";

ImageItem makePlacedImage(const QImage& image,
                          const QPointF& centerWorld,
                          const QSize& viewportSize,
                          double zoom) {
    const double visibleW = std::max(240.0, double(viewportSize.width()) / std::max(0.2, zoom));
    const double rawW = double(image.width()) / std::max(1.0, image.devicePixelRatio());
    const double targetW = std::min(visibleW * 0.48, rawW);
    const QSizeF imgSize(targetW, targetW * double(image.height()) / std::max(1, image.width()));
    ImageItem item;
    item.id = freshId();
    item.image = image;
    item.rect = QRectF(centerWorld - QPointF(imgSize.width() / 2.0, imgSize.height() / 2.0), imgSize);
    return item;
}

} // namespace

void CanvasWidget::createTableShape(int rows, int cols) {
    if (m_mode != InteractionMode::None)
        return;
    if (m_polylineActive)
        finishActivePolyline();
    rows = std::clamp(rows, 1, 12);
    cols = std::clamp(cols, 1, 12);
    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    const QPointF center = screenToWorld(QPointF(width() / 2.0, height() / 2.0));
    const double w = std::clamp(cols * 76.0, 120.0, 720.0);
    const double h = std::clamp(rows * 44.0, 72.0, 520.0);
    ShapeItem table;
    table.id = freshId();
    table.layerId = activeLayerId();
    table.kind = ShapeKind::Rectangle;
    table.color = m_color;
    table.size = m_size;
    table.linePattern = LinePattern::Solid;
    table.closed = true;
    table.label = formatTableSpec(rows, cols);
    table.vertices = {center - QPointF(w / 2.0, h / 2.0), center + QPointF(w / 2.0, h / 2.0)};
    table.bounds = computeShapeBounds(table);
    m_doc.shapes().append(table);
    m_selectedShapeId = table.id;
    m_tool = ToolType::Select;
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Tabla %1×%2 creada ✓").arg(rows).arg(cols));
}

bool CanvasWidget::insertStickerTemplate(const QString& stickerId, StickerStyle style, const QPointF* screenDrop) {
    if (m_mode != InteractionMode::None)
        return false;
    if (m_polylineActive)
        finishActivePolyline();
    const auto tpl = findStickerTemplate(stickerId);
    if (!tpl)
        return false;
    const QPointF centerWorld = screenToWorld(screenDrop ? *screenDrop : QPointF(width() * 0.5, height() * 0.5));
    const double scale = std::clamp(1.0 / std::max(0.25, m_doc.viewport().zoom), 0.65, 1.8);
    const InstantiatedSticker inst =
        instantiateSticker(*tpl, centerWorld,
                           effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground()), style, scale);
    if (inst.shapes.isEmpty() && inst.strokes.isEmpty() && inst.texts.isEmpty())
        return false;

    appendInstantiated(inst);
    return true;
}

bool CanvasWidget::insertLatexFormula(const QString& latex, const QPointF* screenDrop) {
    if (m_mode != InteractionMode::None)
        return false;
    const QString trimmed = latex.trimmed();
    if (trimmed.isEmpty())
        return false;
    if (m_polylineActive)
        finishActivePolyline();
    finishTextEditor(true);

    initMathRenderer();
    const QPointF centerWorld = screenToWorld(screenDrop ? *screenDrop : QPointF(width() * 0.5, height() * 0.5));
    const double scale = std::clamp(1.0 / std::max(0.25, m_doc.viewport().zoom), 0.7, 1.6);

    TextItem item;
    item.id = freshId();
    item.layerId = activeLayerId();
    item.text = trimmed;
    item.isLatex = true;
    item.fontSize = 32.0 * scale;
    item.color = isCurrentSheetDark() ? QColor(QStringLiteral("#F5F5F7"))
                                      : QColor(QStringLiteral("#1D1D1F"));
    const QSizeF sz = measureLatexFormula(item.text, item.fontSize, true);
    item.pos = centerWorld - QPointF(sz.width() * 0.5, sz.height() * 0.5);
    item.bounds = textBounds(item);

    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    m_doc.texts().append(item);
    m_selectedTextId = item.id;
    m_tool = ToolType::Select;
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit stateChanged();
    update();
    return true;
}

bool CanvasWidget::insertSeal(const QString& text, const QColor& color) {
    if (m_mode != InteractionMode::None)
        return false;
    if (m_polylineActive)
        finishActivePolyline();
    const QPointF centerWorld = screenToWorld(QPointF(width() * 0.5, height() * 0.5));
    const double scale = std::clamp(1.0 / std::max(0.25, m_doc.viewport().zoom), 0.65, 1.8);
    const InstantiatedSticker inst = instantiateSeal(text, color, centerWorld,
                                                     effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground()), scale);
    appendInstantiated(inst);
    return true;
}

void CanvasWidget::appendInstantiated(const InstantiatedSticker& inst) {
    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    for (auto shape : inst.shapes) {
        shape.layerId = activeLayerId();
        m_doc.shapes().append(shape);
        m_selectedShapeIds.insert(shape.id);
    }
    for (auto stroke : inst.strokes) {
        stroke.layerId = activeLayerId();
        m_doc.strokes().append(stroke);
        m_selectedStrokeIds.insert(stroke.id);
    }
    for (auto text : inst.texts) {
        text.layerId = activeLayerId();
        m_doc.texts().append(text);
        m_selectedTextIds.insert(text.id);
    }
    m_tool = ToolType::Lasso;
    m_lassoBounds = lassoSelectionBounds();
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit toastRequested(inst.title + QStringLiteral(" ✓"));
    emit stateChanged();
    update();
}

PageData CanvasWidget::selectedItems() const {
    const auto ids = selectedItemIds();
    PageData copy;
    for (const auto& item : m_doc.strokes()) {
        if (ids.contains(item.id))
            copy.strokes.append(item);
    }
    for (const auto& item : m_doc.shapes()) {
        if (ids.contains(item.id)
            || (!item.shadeBoundary.isEmpty()
                && std::all_of(item.shadeBoundary.keyBegin(), item.shadeBoundary.keyEnd(),
                               [&](const auto& id) { return ids.contains(id); }))) {
            copy.shapes.append(item);
        }
    }
    for (const auto& item : m_doc.images()) {
        if (!item.isPdfPage && ids.contains(item.id))
            copy.images.append(item);
    }
    for (const auto& item : m_doc.texts()) {
        if (ids.contains(item.id))
            copy.texts.append(item);
    }
    return copy;
}

bool CanvasWidget::copySelection() {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return false;
    const PageData copy = selectedItems();
    if (copy.strokes.isEmpty() && copy.shapes.isEmpty() && copy.images.isEmpty()
        && copy.texts.isEmpty()) {
        return false;
    }
    bool valid = true;
    const auto object = serializePage(copy, valid);
    if (!valid)
        return false;
    auto* data = new QMimeData;
    data->setData(objectMimeType, QJsonDocument(object).toJson(QJsonDocument::Compact));
    QGuiApplication::clipboard()->setMimeData(data);
    emit toastRequested(tr("Selección copiada"));
    return true;
}

void CanvasWidget::cutSelection() {
    if (isSelectionLocked()) {
        emit toastRequested(tr("Desbloquea la selección antes de cortarla"));
        return;
    }
    if (copySelection())
        deleteSelection();
}

bool CanvasWidget::canPaste() {
    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    return mime && (mime->hasFormat(objectMimeType) || mime->hasImage() || mime->hasUrls());
}

bool CanvasWidget::placeItems(const PageData& items, const QPointF& center) {
    const DocumentSnapshot source{items.strokes, items.shapes, items.images, items.texts, {}, {}, {}, {}};
    QSet<QString> ids;
    QRectF bounds;
    auto include = [&](const auto& vec, auto extent) {
        for (const auto& item : vec) {
            ids.insert(item.id);
            bounds = bounds.united(extent(item));
        }
    };
    include(items.strokes, [](const auto& item) { return item.bounds; });
    include(items.shapes, [](const auto& item) { return item.bounds; });
    include(items.texts, [](const auto& item) { return item.bounds; });
    include(items.images, [](const auto& item) { return item.rect; });
    if (ids.isEmpty())
        return false;
    if (m_polylineActive)
        finishActivePolyline();
    cloneObjects(source, ids, center - bounds.center(), ids.size() > 1, true);
    return true;
}

// Todo junto y sin nada propio de la página de donde sale: ni capa, ni paso de la clase, ni candado.
bool CanvasWidget::saveSelectionAsSeal() {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return false;
    PageData copy = selectedItems();
    const QString group = freshId();
    const bool several = copy.strokes.size() + copy.shapes.size() + copy.images.size() + copy.texts.size() > 1;
    const auto clean = [&](auto& items) {
        for (auto& item : items) {
            item.layerId.clear();
            item.step = 0;
            if (several)
                item.groupId = group;
            if constexpr (requires { item.locked; })
                item.locked = false;
        }
    };
    clean(copy.strokes);
    clean(copy.shapes);
    clean(copy.images);
    clean(copy.texts);
    const auto slices = pageSlices(copy);
    if (slices.isEmpty() || slices.first().isEmpty())
        return false;
    const LayerSlice& slice = slices.first();
    bool valid = true;
    const auto object = serializePage(copy, valid);

    const QRectF area = slice.bounds();
    const double scale = std::min(4.0, 360.0 / std::max({1.0, area.width(), area.height()}));
    constexpr double kEdge = 14.0;
    QImage preview((area.size() * scale + QSizeF(2 * kEdge, 2 * kEdge)).toSize(), QImage::Format_ARGB32_Premultiplied);
    preview.fill(Qt::transparent);
    {
        QPainter p(&preview);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        p.setPen(Qt::NoPen);
        p.setBrush(paperColor()); // sobre su papel: una tinta oscura no se vería en el panel oscuro
        p.drawRoundedRect(QRectF(preview.rect()), 24.0, 24.0);
        p.translate(kEdge, kEdge);
        p.scale(scale, scale);
        p.translate(-area.topLeft());
        slice.draw(p, !isCurrentSheetDark());
    }
    const QString base = savedSealsDir() + QStringLiteral("/%1-%2").arg(QDateTime::currentMSecsSinceEpoch(), 14, 10, QLatin1Char('0')).arg(group.left(8));
    QDir().mkpath(savedSealsDir());
    QSaveFile data(base + QStringLiteral(".json"));
    const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (!valid || !data.open(QIODevice::WriteOnly) || data.write(bytes) != bytes.size() || !data.commit()
        || !preview.save(base + QStringLiteral(".png"))) {
        QFile::remove(base + QStringLiteral(".json"));
        emit toastRequested(tr("No se pudo guardar el sello"));
        return false;
    }
    emit toastRequested(tr("Guardado en tus sellos ✓"));
    return true;
}

bool CanvasWidget::insertSavedSeal(const QString& preview) {
    if (m_mode != InteractionMode::None)
        return false;
    if (!isActiveLayerEditable()) {
        emit toastRequested(tr("La capa activa está oculta o bloqueada"));
        return false;
    }
    QFile file(savedSealData(preview));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const auto document = QJsonDocument::fromJson(file.readAll());
    return document.isObject() && placeItems(deserializePage(document.object()), screenToWorld(QRectF(rect()).center()));
}

bool CanvasWidget::pasteFromClipboard(std::optional<QPointF> at) {
    if (m_mode != InteractionMode::None)
        return false;
    if (!isActiveLayerEditable()) {
        emit toastRequested(tr("La capa activa está oculta o bloqueada"));
        return false;
    }
    const QPointF place = at.value_or(screenToWorld(QRectF(rect()).center()));
    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    if (mime && mime->hasFormat(objectMimeType)) {
        const auto document = QJsonDocument::fromJson(mime->data(objectMimeType));
        if (!document.isObject())
            return false;
        return placeItems(deserializePage(document.object()), place);
    }
    const QImage image = QGuiApplication::clipboard()->image();
    if (image.isNull() && mime && mime->hasUrls()) {
        for (const QUrl& url : mime->urls()) {
            const QString local = url.toLocalFile();
            if (local.isEmpty())
                continue;
            if (local.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive))
                return importPdfFile(local);
            if (importImageFile(local))
                return true;
        }
    }
    if (image.isNull())
        return false;
    if (m_polylineActive)
        finishActivePolyline();
    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    if (m_tool != ToolType::Select)
        m_tool = ToolType::Lasso;
    ImageItem item = makePlacedImage(
        image, place, size(), m_doc.viewport().zoom);
    item.layerId = activeLayerId();
    m_doc.images().append(item);
    m_selectedImageId = item.id;
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Imagen pegada ✓"));
    return true;
}

bool CanvasWidget::importImageFile(const QString& path) {
    if (m_mode != InteractionMode::None)
        return false;
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QSize source = reader.size();
    if (source.width() > 4096 || source.height() > 4096)
        reader.setScaledSize(source.scaled(4096, 4096, Qt::KeepAspectRatio));
    const QImage image = reader.read();
    if (image.isNull()) {
        emit toastRequested(QStringLiteral("No se pudo abrir la imagen"));
        return false;
    }
    if (m_polylineActive)
        finishActivePolyline();
    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    if (m_tool != ToolType::Select)
        m_tool = ToolType::Lasso;
    ImageItem item = makePlacedImage(
        image, screenToWorld(QPointF(width() / 2.0, height() / 2.0)), size(), m_doc.viewport().zoom);
    item.layerId = activeLayerId();
    m_doc.images().append(item);
    m_selectedImageId = item.id;
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Imagen insertada ✓"));
    return true;
}

bool CanvasWidget::importPdfFile(const QString& path, bool newNotebook) {
    if (m_mode != InteractionMode::None)
        return false;
    const auto imported = importPdfPages(path, 0.0);
    if (imported.isEmpty()) {
        emit toastRequested(tr("No se pudo importar el PDF"));
        return false;
    }
    if (!preparePageChange())
        return false;
    if (newNotebook)
        newDocument();
    m_doc.insertPdfPages(imported, true);
    afterPageLoaded(true);
    emit toastRequested(tr("PDF importado · %1 páginas").arg(imported.size()));
    return true;
}


bool CanvasWidget::insertStickerFile(const QString& filePath) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray bytes = file.readAll();
    if (bytes.isEmpty())
        return false;

    QBuffer probe;
    probe.setData(bytes);
    probe.open(QIODevice::ReadOnly);
    QImageReader reader(&probe);
    reader.setAutoTransform(true);
    const bool isAnim = reader.supportsAnimation() && reader.imageCount() > 1;
    const QImage firstFrame = reader.read();
    if (firstFrame.isNull())
        return false;

    finishTextEditor(true);
    clearSelection();
    const Viewport& vp = m_doc.viewport();
    const double zoom = std::max(0.05, vp.zoom);
    const QPointF centerWorld = screenToWorld(QPointF(width() * 0.52, height() * 0.50));
    const double maxSide = 180.0 / zoom;
    const double aspect = double(firstFrame.width()) / std::max(1, firstFrame.height());
    double w = maxSide;
    double h = maxSide;
    if (aspect >= 1.0)
        h = maxSide / aspect;
    else
        w = maxSide * aspect;

    ImageItem item;
    item.id = freshId();
    item.layerId = activeLayerId();
    item.rect = QRectF(centerWorld.x() - w * 0.5, centerWorld.y() - h * 0.5, w, h);
    item.image = firstFrame;
    item.isSticker = true;
    item.stickerSourcePath = filePath;
    if (isAnim)
        item.animatedBytes = bytes;

    pushUndoSnapshot(currentSnapshot());
    m_doc.images().append(item);
    m_selectedImageId = item.id;
    m_tool = ToolType::Select;
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit stateChanged();
    return true;
}


void CanvasWidget::insertLatexFormulaAtCenter() {
    if (m_mode != InteractionMode::None)
        return;
    finishTextEditor(true);
    clearSelection();
    const QPointF centerScreen(width() * 0.5, height() * 0.48);
    const QPointF centerWorld = screenToWorld(centerScreen);
    TextItem draft;
    draft.id = freshId();
    draft.layerId = activeLayerId();
    draft.pos = centerWorld;
    draft.color = m_color;
    draft.fontSize = 32.0;
    draft.isLatex = true;
    const QPointF anchorScreen(std::max(24.0, centerScreen.x() - 130.0),
                               std::max(84.0, centerScreen.y() - 18.0));
    openInlineTextEditor(draft, anchorScreen, {});
}


} // namespace finily
