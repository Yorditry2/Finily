#include "CanvasWidget.h"
#include "CanvasWidgetInternal.h"
#include "core/ShapeProtocols.h"
#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/ElementsLibrary.h"
#include "engine/GeometryEngine.h"
#include "engine/MathRenderEngine.h"
#include "engine/PdfEngine.h"
#include "engine/TextEngine.h"

#include <QBuffer>
#include <QClipboard>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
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
QString CanvasWidget::saveSelection() {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return {};
    PageData copy = selectedItems();
    if (copy.strokes.isEmpty() && copy.shapes.isEmpty() && copy.images.isEmpty() && copy.texts.isEmpty())
        return {};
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
    // Lo que tenga escrito sirve para encontrarlo después.
    QStringList words;
    for (const TextItem& text : std::as_const(copy.texts))
        if (!text.isLatex)
            words.append(text.text);
    const QString path = elements::saveDrawing(elements::root(), words.join(QLatin1Char(' ')), copy);
    if (path.isEmpty())
        emit toastRequested(tr("No se pudo guardar"));
    return path;
}

// Una pieza de Elementos. Las fotos entran a su tamaño; las pegatinas, pequeñas y listas para acomodar.
bool CanvasWidget::insertElement(const QString& path) {
    if (m_mode != InteractionMode::None)
        return false;
    if (!isActiveLayerEditable()) {
        emit toastRequested(tr("La capa activa está oculta o bloqueada"));
        return false;
    }
    if (!elements::isDrawing(path)) {
        const QString suffix = QFileInfo(path).suffix().toLower();
        const bool photo = suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg");
        return photo ? importImageFile(path) : insertStickerFile(path);
    }
    auto items = elements::loadDrawing(path);
    if (!items)
        return false;
    elements::adaptInks(*items, paperColor());
    return placeItems(*items, screenToWorld(QRectF(rect()).center()));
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
