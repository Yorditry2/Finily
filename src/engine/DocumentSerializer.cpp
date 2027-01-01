#include "engine/PageTemplates.h"
#include "engine/UserTemplates.h"
#include "engine/DocumentSerializer.h"

#include "core/FontCatalog.h"
#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/PdfEngine.h"
#include "engine/PdfKeeper.h"
#include "engine/PdfPageCache.h"
#include "engine/PageBackdrop.h"

#include <QBuffer>
#include <QCache>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QThread>
#include <QThreadPool>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <future>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace finily {
namespace {

QJsonObject strokeJson(const Stroke& s) {
    QJsonArray points;
    for (const auto& p : s.points)
        points.append(QJsonArray{p.x, p.y, p.pressure, double(p.timestampMs), p.tiltX, p.tiltY});
    QJsonObject o{{"id", s.id},
            {"groupId", s.groupId},
            {"tool", int(s.tool)},
            {"color", s.color.name(QColor::HexArgb)},
            {"size", s.size},
            {"opacity", s.opacity},
            {"linePattern", int(s.linePattern)},
            {"pressureProfile", int(s.pressureProfile)},
            {"pressureSensitivity", s.pressureSensitivity},
            {"hasHardwarePressure", s.hasHardwarePressure},
            {"tipStyle", s.tipStyle},
            {"points", points}};
    if (s.pressureProfile == PressureProfile::Custom)
        o.insert(QStringLiteral("pressureCurve"), pressureCurveToJson(s.pressureCurve));
    if (s.fluid)
        o.insert(QStringLiteral("fluid"), true);
    if (s.downstrokeContrast)
        o.insert(QStringLiteral("downstrokeContrast"), true);
    if (!s.contours.isEmpty()) {
        QJsonArray contours;
        for (const int start : s.contours)
            contours.append(start);
        o.insert(QStringLiteral("contours"), contours);
    }
    if (s.step > 0)
        o.insert(QStringLiteral("step"), s.step);
    if (!s.layerId.isEmpty())
        o.insert(QStringLiteral("layerId"), s.layerId);
    return o;
}

QJsonObject shapeJson(const ShapeItem& shape) {
    QJsonArray vertices;
    for (auto p : shape.vertices)
        vertices.append(QJsonArray{p.x(), p.y()});
    QJsonObject result{{"id", shape.id},
                       {"groupId", shape.groupId},
                       {"kind", int(shape.kind)},
                       {"color", shape.color.name(QColor::HexArgb)},
                       {"size", shape.size},
                       {"opacity", shape.opacity},
                       {"linePattern", int(shape.linePattern)},
                       {"lineEnding", int(shape.lineEnding)},
                       {"closed", shape.closed},
                       {"locked", shape.locked},
                       {"solidKind", shape.solidKind},
                       {"vertices", vertices}};
    if (shape.step > 0)
        result.insert("step", shape.step);
    if (shape.baseLayer)
        result.insert("baseLayer", true);
    if (!shape.layerId.isEmpty())
        result.insert(QStringLiteral("layerId"), shape.layerId);
    if (!shape.label.isEmpty())
        result.insert("label", shape.label);
    if (shape.dimensionGap >= 0.0)
        result.insert("dimensionGap", shape.dimensionGap);
    if (shape.shapeVariant >= 0)
        result.insert("shapeVariant", shape.shapeVariant);
    if (shape.fromShapeTool)
        result.insert("fromShapeTool", true);
    if (shape.fillColor.isValid()) {
        result.insert("fillColor", shape.fillColor.name(QColor::HexArgb));
        result.insert("fillOpacity", std::clamp(shape.fillOpacity, 0.05, 1.0));
    }
    if (shape.kind == ShapeKind::ShadedRegion) {
        result.insert("shadePattern", int(shape.shadePattern));
        if (shape.shadeLayer > 0)
            result.insert("shadeLayer", shape.shadeLayer);
        if (!shape.shadeBoundary.isEmpty()) {
            QJsonObject boundary;
            for (auto it = shape.shadeBoundary.cbegin(); it != shape.shadeBoundary.cend(); ++it)
                boundary.insert(it.key(), it.value());
            result.insert("shadeBoundary", boundary);
            result.insert("shadeProbe", QJsonArray{shape.shadeProbe.x(), shape.shadeProbe.y()});
            result.insert("shadeVisible", shape.shadeVisible);
        }
        if (!shape.shadeContourStarts.isEmpty()) {
            QJsonArray starts;
            for (int start : shape.shadeContourStarts)
                starts.append(start);
            result.insert("shadeContourStarts", starts);
        }
    }
    if (shape.attachmentsKnown) {
        QJsonArray links;
        for (const auto& attachment : shape.attachments) {
            links.append(QJsonArray{attachment.vertex, attachment.targetId,
                                    attachment.edge, attachment.position});
        }
        result.insert("attachments", links);
    }
    return result;
}

// PNG ya codificado de las imágenes añadidas en esta sesión, por cacheKey (cambia si cambia un solo píxel).
// Las que venían en el archivo llevan sus bytes en ImageItem::pngBytes. Coste en KB, con tope.
struct PngCache {
    QMutex mutex;
    QCache<qint64, QByteArray> entries{32 * 1024};
};

PngCache& pngCache() {
    static PngCache cache;
    return cache;
}

QByteArray pngBytes(const ImageItem& item) {
    const QImage& image = item.image;
    if (!item.pngBytes.isEmpty() && item.pngKey == image.cacheKey())
        return item.pngBytes;
    {
        QMutexLocker locker(&pngCache().mutex);
        if (const QByteArray* known = pngCache().entries.object(image.cacheKey()))
            return *known;
    }
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "PNG"))
        return {};
    png.squeeze();
    QMutexLocker locker(&pngCache().mutex);
    pngCache().entries.insert(image.cacheKey(), new QByteArray(png), 1 + png.size() / 1024);
    return png;
}

QJsonValue base64Json(const QByteArray& bytes) {
    const QByteArray encoded = bytes.toBase64();
    return QJsonValue(QLatin1StringView(encoded)); // sin pasar por UTF-16: la mitad de memoria
}

QByteArray bytesFromBase64Json(const QJsonValue& value) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    return value.toStringView().visit([](auto text) {
        if constexpr (std::is_same_v<decltype(text), QLatin1StringView>)
            return QByteArray::fromBase64(QByteArray::fromRawData(text.data(), text.size()));
        else
            return QByteArray::fromBase64(text.toString().toLatin1());
    });
#else
    return QByteArray::fromBase64(value.toString().toLatin1());
#endif
}

QMutex& coverThumbMutex() {
    static QMutex mutex;
    return mutex;
}

// Un solo hilo: las portadas se escriben en el orden en que se pidieron.
QThreadPool& coverPool() {
    static QThreadPool* pool = [] {
        auto* p = new QThreadPool;
        p->setMaxThreadCount(1);
        qAddPostRoutine(waitForCoverThumbnails);
        return p;
    }();
    return *pool;
}

struct CoverRequests {
    QMutex mutex;
    QHash<QString, quint64> latest;
    quint64 counter = 0;
};

CoverRequests& coverRequests() {
    static CoverRequests requests;
    return requests;
}

QString coverThumbnailFile(const QString& notebookPath) {
    const QString abs = QFileInfo(notebookPath).absoluteFilePath();
    const QByteArray hash = QCryptographicHash::hash(abs.toUtf8(), QCryptographicHash::Sha1).toHex();
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
           + QStringLiteral("/thumbs/") + QString::fromLatin1(hash) + QStringLiteral("-v2.png");
}

QImage readFreshCover(const QString& file, const QDateTime& notebookModified) {
    const QFileInfo info(file);
    if (!info.exists() || (notebookModified.isValid() && info.lastModified() < notebookModified.addSecs(-2)))
        return {};
    QImage cached(file);
    cached.setDevicePixelRatio(2.0);
    return cached;
}

void saveCoverThumbnailUnlocked(const QString& notebookPath, const QImage& thumbnail) {
    const QString thumbPath = coverThumbnailFile(notebookPath);
    if (thumbnail.isNull()) {
        QFile::remove(thumbPath);
        return;
    }
    QDir().mkpath(QFileInfo(thumbPath).absolutePath());
    // Miniatura del formato anterior (siempre vertical).
    QFile::remove(QString(thumbPath).replace(QStringLiteral("-v2.png"), QStringLiteral(".png")));
    QSaveFile file(thumbPath);
    if (!file.open(QIODevice::WriteOnly))
        return;
    if (!thumbnail.save(&file, "PNG")) {
        file.cancelWriting();
        return;
    }
    file.commit();
}

bool pageHasContent(const PageData& page) {
    return !page.strokes.isEmpty() || !page.shapes.isEmpty()
        || !page.images.isEmpty() || !page.texts.isEmpty();
}


} // namespace

QString autosavePath() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
         + QStringLiteral("/autosave.json");
}

PageFormat olderPageFormat(PageFormat format) {
    switch (format) {
    case PageFormat::Tablet: return PageFormat::LegalLandscape;
    case PageFormat::TabletPortrait: return PageFormat::Legal;
    default: return format;
    }
}

PageFormat storedPageFormat(const QJsonObject& root) {
    const PageFormat known = pageFormatFromInt(root.value("pageFormat").toInt(int(PageFormat::Infinite)));
    return pageFormatFromInt(root.value("pageFormatExact").toInt(int(known)), known);
}

QJsonObject documentSettings(ShapeKind kind, bool hold, bool guides, bool swap,
                             PressureProfile profile, ThemeId theme,
                             BackgroundTemplate tpl, Viewport viewport,
                             PageFormat pageFormat,
                             double templateScale,
                             int coverColorIndex,
                             int coverIconIndex,
                             const QColor& customBackground,
                             DocumentKind docKind,
                             const PressureCurve& pressureCurve,
                             const QString& coverDesign) {
    QJsonObject obj{{"shapeKind", int(kind)},
                    {"holdToShapeEnabled", hold},
                    {"smartGuidesEnabled", guides},
                    {"swapPenButtons", swap},
                    {"pressureProfile", int(profile)},
                    {"theme", int(theme)},
                    {"template", int(tpl)},
                    {"templateScale", clampTemplateScale(templateScale)},
                    {"pageFormat", int(olderPageFormat(pageFormat))},
                    {"viewport", QJsonObject{{"x", viewport.x}, {"y", viewport.y}, {"zoom", viewport.zoom}}}};
    if (olderPageFormat(pageFormat) != pageFormat)
        obj.insert(QStringLiteral("pageFormatExact"), int(pageFormat));
    if (coverColorIndex >= 0)
        obj.insert(QStringLiteral("coverColor"), coverColorIndex);
    if (coverIconIndex > 0)
        obj.insert(QStringLiteral("coverIcon"), coverIconIndex);
    if (!coverDesign.isEmpty())
        obj.insert(QStringLiteral("coverDesign"), coverDesign);
    if (customBackground.isValid())
        obj.insert(QStringLiteral("customBackground"), customBackground.name(QColor::HexRgb));
    obj.insert(QStringLiteral("docKind"), int(docKind));
    if (profile == PressureProfile::Custom)
        obj.insert(QStringLiteral("pressureCurve"), pressureCurveToJson(pressureCurve));
    return obj;
}

QJsonObject serializePage(const PageData& document, bool& valid) {
    QJsonArray strokes, shapes, images, texts;
    for (const auto& stroke : document.strokes)
        strokes.append(strokeJson(stroke));
    for (const auto& shape : document.shapes)
        shapes.append(shapeJson(shape));
    for (const auto& item : document.texts) {
        QJsonObject obj{{"id", item.id},
                        {"groupId", item.groupId},
                        {"pos", QJsonArray{item.pos.x(), item.pos.y()}},
                        {"text", item.text},
                        {"color", item.color.name(QColor::HexArgb)},
                        {"fontSize", item.fontSize},
                        {"locked", item.locked}};
        if (item.step > 0)
            obj.insert(QStringLiteral("step"), item.step);
        if (item.fontFamilyIndex != 0)
            obj.insert(QStringLiteral("fontFamily"), item.fontFamilyIndex);
        if (item.bold)
            obj.insert(QStringLiteral("bold"), true);
        if (item.italic)
            obj.insert(QStringLiteral("italic"), true);
        if (item.baseLayer)
            obj.insert(QStringLiteral("baseLayer"), true);
        if (!item.layerId.isEmpty())
            obj.insert(QStringLiteral("layerId"), item.layerId);
        if (std::abs(item.wrapWidth) > 1e-6)
            obj.insert(QStringLiteral("wrapWidth"), item.wrapWidth);
        if (std::abs(item.rotationDeg) > 1e-6)
            obj.insert(QStringLiteral("rot"), item.rotationDeg);
        if (std::abs(item.lineHeight - 1.22) > 1e-6)
            obj.insert(QStringLiteral("lh"), item.lineHeight);
        if (std::abs(item.letterSpacing) > 1e-6)
            obj.insert(QStringLiteral("ls"), item.letterSpacing);
        if (item.align != TextAlign::Left)
            obj.insert(QStringLiteral("align"), int(item.align));
        if (item.listKind != TextListKind::None)
            obj.insert(QStringLiteral("list"), int(item.listKind));
        if (item.effect != TextEffect::None)
            obj.insert(QStringLiteral("fx"), int(item.effect));
        if (item.effectColor.isValid())
            obj.insert(QStringLiteral("fxColor"), item.effectColor.name(QColor::HexArgb));
        if (item.isLatex)
            obj.insert(QStringLiteral("latex"), true);
        if (item.isCalcResult) {
            obj.insert(QStringLiteral("calcResult"), true);
            if (!item.calcSourceStrokeIds.isEmpty()) {
                QJsonArray sources;
                for (const QString& sid : item.calcSourceStrokeIds)
                    sources.append(sid);
                obj.insert(QStringLiteral("calcSources"), sources);
            }
        }
        texts.append(obj);
    }
    for (const auto& image : document.images) {
        const bool hasLinkedPdfRef = image.isPdfPage && image.pdfPageIndex >= 0
            && !image.pdfSourcePath.isEmpty();
        const bool linkedPdfExists = hasLinkedPdfRef && QFileInfo::exists(image.pdfSourcePath);
        if (!hasLinkedPdfRef && image.image.isNull())
            continue;
        if (linkedPdfExists)
            keepPdf(image.pdfSourcePath);
        const QJsonArray rectJson{image.rect.x(), image.rect.y(),
                                  image.rect.width(), image.rect.height()};
        QJsonObject value{{"id", image.id},
                          {"groupId", image.groupId},
                          {"rect", rectJson},
                          {"isPdfPage", image.isPdfPage},
                          {"pdfPageIndex", image.pdfPageIndex},
                          {"pdfSourcePath", image.pdfSourcePath},
                          {"locked", image.locked}};
        if (image.step > 0)
            value.insert(QStringLiteral("step"), image.step);
        if (image.opacity < 0.999)
            value.insert(QStringLiteral("opacity"), image.opacity);
        if (image.baseLayer)
            value.insert(QStringLiteral("baseLayer"), true);
        if (!image.layerId.isEmpty())
            value.insert(QStringLiteral("layerId"), image.layerId);
        if (!image.animatedBytes.isEmpty()) {
            value.insert(QStringLiteral("animatedData"), base64Json(image.animatedBytes));
            if (image.animatedPaused)
                value.insert(QStringLiteral("animatedPaused"), true);
        }
        if (image.isSticker)
            value.insert(QStringLiteral("isSticker"), true);
        if (!image.stickerSourcePath.isEmpty())
            value.insert(QStringLiteral("stickerSourcePath"), image.stickerSourcePath);
        if (image.flippedH)
            value.insert(QStringLiteral("flippedH"), true);
        if (image.rounded)
            value.insert(QStringLiteral("rounded"), true);
        if (std::abs(image.rotationDeg) > 1e-4)
            value.insert(QStringLiteral("rotationDeg"), image.rotationDeg);
        // Las páginas PDF enlazadas a su archivo origen se renderizan a demanda desde PdfPageCache;
        // omitir el PNG base64 evita archivos .finily / autosave.json de cientos de MB.
        if (!linkedPdfExists && !image.image.isNull()) {
            const QByteArray png = pngBytes(image);
            if (png.isEmpty()) {
                valid = false;
                return {};
            }
            value.insert("png", base64Json(png));
        }
        images.append(value);
    }
    QJsonObject page{{"strokes", strokes},
                     {"shapes", shapes},
                     {"images", images},
                     {"texts", texts},
                     {"viewport", QJsonObject{{"x", document.viewport.x},
                                              {"y", document.viewport.y},
                                              {"zoom", document.viewport.zoom}}}};
    if (document.background)
        page.insert("pageBackground", int(*document.background));
    if (!document.title.trimmed().isEmpty())
        page.insert("title", document.title.trimmed().left(120));
    if (document.marked)
        page.insert("marked", true);
    if (!document.id.isEmpty())
        page.insert("pageId", document.id);
    if (!document.notesSourcePageId.isEmpty())
        page.insert("notesSourcePageId", document.notesSourcePageId);
    if (!document.notesSheetRect.isEmpty() && isFinite(document.notesSheetRect.width())
        && isFinite(document.notesSheetRect.height())) {
        page.insert("notesSheetRect", QJsonArray{document.notesSheetRect.x(), document.notesSheetRect.y(),
                                                 document.notesSheetRect.width(), document.notesSheetRect.height()});
    }
    QJsonArray scenes;
    for (const QRectF& r : document.scenes)
        if (isFinite(r.x()) && isFinite(r.y()) && isFinite(r.width()) && isFinite(r.height()))
            scenes.append(QJsonArray{r.x(), r.y(), r.width(), r.height()});
    if (!scenes.isEmpty())
        page.insert("scenes", scenes);
    if (!document.noteAnchors.isEmpty()) {
        QJsonArray anchors;
        for (const auto& na : document.noteAnchors) {
            if (!isFinite(na.rect.x()) || !isFinite(na.rect.y())
                || !isFinite(na.rect.width()) || !isFinite(na.rect.height()))
                continue;
            QJsonObject ao{
                {"id", na.id},
                {"number", na.number},
                {"rect", QJsonArray{na.rect.x(), na.rect.y(), na.rect.width(), na.rect.height()}},
                {"targetPageId", na.targetPageId},
                {"targetAnchorId", na.targetAnchorId},
                {"color", na.color.name(QColor::HexArgb)},
                {"isReturn", na.isReturn},
            };
            if (!na.label.isEmpty())
                ao.insert("label", na.label);
            anchors.append(ao);
        }
        if (!anchors.isEmpty())
            page.insert("noteAnchors", anchors);
    }
    if (!document.layers.isEmpty()) {
        QJsonArray layersArr;
        for (const auto& layer : document.layers) {
            layersArr.append(QJsonObject{
                {"id", layer.id},
                {"name", layer.name},
                {"visible", layer.visible},
                {"locked", layer.locked},
                {"opacity", std::clamp(layer.opacity, 0.05, 1.0)},
            });
        }
        page.insert(QStringLiteral("layers"), layersArr);
        if (!document.activeLayerId.isEmpty())
            page.insert(QStringLiteral("activeLayerId"), document.activeLayerId);
    }
    if (document.backdrop && document.backdrop->isValid()) {
        const auto& backdrop = *document.backdrop;
        QJsonObject bg{{"solid", backdrop.solidColor.name(QColor::HexArgb)}};
        if (backdrop.gradientEndColor.isValid())
            bg.insert("end", backdrop.gradientEndColor.name(QColor::HexArgb));
        if (std::abs(backdrop.gradientAngleDeg - 135.0) > 1e-6)
            bg.insert("angle", backdrop.gradientAngleDeg);
        page.insert("backdrop", bg);
    }
    return page;
}

bool serializePages(const QVector<PageData>& pages, SerializedPages& out) {
    out = {QByteArrayLiteral("["), 0, {}};
    auto append = [&out](const PageData& page) {
        bool valid = true;
        const QJsonObject object = serializePage(page, valid);
        if (!valid)
            return false;
        if (out.count++ > 0)
            out.json += ',';
        out.json += QJsonDocument(object).toJson(QJsonDocument::Compact);
        if (page.background && isUserTemplate(*page.background))
            out.userTemplates.insert(int(*page.background));
        return true;
    };
    if (pages.isEmpty() && !append(PageData{}))
        return false;
    for (const auto& page : pages) {
        if (!append(page))
            return false;
    }
    out.json += ']';
    return true;
}

bool writeSerializedDocumentToFile(const QString& path, const SerializedPages& pages,
                                   int currentPage, QJsonObject root, bool newFile) {
    if (path.isEmpty() || pages.count == 0)
        return false;
    static QMutex writeMutex;
    QMutexLocker writeLocker(&writeMutex);

    const QString parentDir = QFileInfo(path).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir))
        return false;

    const int clampedPage = std::clamp(currentPage, 0, pages.count - 1);
    root.remove("viewport");
    root.insert("version", 5);
    // Las hojas propias viajan dentro. La clave ordena justo después de «pages»: así los demás datos
    // siguen al principio o al final del archivo, que es lo único que lee readNotebookMetadata.
    QSet<int> used = pages.userTemplates;
    used.insert(root.value("template").toInt());
    QJsonObject sheets;
    for (const int id : std::as_const(used)) {
        if (const QByteArray data = userTemplateData(BackgroundTemplate(id)); !data.isEmpty())
            sheets.insert(QString::number(id), QString::fromLatin1(data.toBase64()));
    }
    root.remove("pagesSheets");
    if (!sheets.isEmpty())
        root.insert("pagesSheets", sheets);
    root.insert("pages", QString()); // hueco: aquí va el texto ya preparado de las páginas
    root.insert("currentPageIndex", clampedPage);
    const QByteArray frame = QJsonDocument(root).toJson(QJsonDocument::Compact);
    const QByteArray slot = QByteArrayLiteral("\"pages\":\"\"");
    const qsizetype cut = frame.indexOf(slot);
    if (cut < 0)
        return false;
    const QByteArrayView head = QByteArrayView(frame).first(cut + slot.size() - 2);
    const QByteArrayView tail = QByteArrayView(frame).sliced(cut + slot.size());
    auto writeTo = [&](QIODevice& device) {
        for (const QByteArrayView part : {head, QByteArrayView(pages.json), tail}) {
            if (device.write(part.data(), part.size()) != part.size())
                return false;
        }
        return true;
    };
    if (newFile) {
        // Escribir en el temporal y publicarlo en la misma carpeta sin reemplazar otro cuaderno.
        QTemporaryFile pending(parentDir + QStringLiteral("/.finily-XXXXXX"));
        if (!pending.open() || !writeTo(pending) || !pending.flush()
            || !pending.rename(path)) {
            return false;
        }
        pending.setAutoRemove(false);
        return true;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    if (!writeTo(file)) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

bool serializeDocumentToFile(const QString& path, const QVector<PageData>& pages,
                             int currentPage, QJsonObject root, bool newFile) {
    if (path.isEmpty())
        return false;
    SerializedPages serialized;
    if (!serializePages(pages, serialized))
        return false;
    return writeSerializedDocumentToFile(path, serialized, currentPage, std::move(root), newFile);
}

QJsonObject loadDocumentFromFile(const QString& path, QString* outError) {
    if (outError)
        outError->clear();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (outError)
            *outError = QStringLiteral("No se pudo abrir el archivo: %1").arg(file.errorString());
        return {};
    }
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        if (outError)
            *outError = QStringLiteral("El archivo está dañado o no es un cuaderno Finily válido.");
        return {};
    }
    const auto root = doc.object();
    const int version = root.value("version").toInt();
    if (version > 5) {
        if (outError) {
            *outError = QStringLiteral(
                "Este cuaderno fue creado con una versión más reciente de Finily (v%1). Actualiza la app para abrirlo.")
                            .arg(version);
        }
        return {};
    }
    if (version < 1) {
        if (outError)
            *outError = QStringLiteral("El formato del cuaderno no es válido o está incompleto.");
        return {};
    }
    if (version < 5 && !root.value("strokes").isArray()) {
        if (outError)
            *outError = QStringLiteral("El formato del cuaderno no es válido o está incompleto.");
        return {};
    }
    if (version == 5) {
        if (!root.value("pages").isArray() || root.value("pages").toArray().isEmpty()) {
            if (outError)
                *outError = QStringLiteral("El formato del cuaderno no es válido o está incompleto.");
            return {};
        }
        for (const auto& value : root.value("pages").toArray()) {
            if (!value.isObject() || !value.toObject().value("strokes").isArray()) {
                if (outError)
                    *outError = QStringLiteral("El formato del cuaderno no es válido o está incompleto.");
                return {};
            }
        }
    }
    const QJsonObject sheets = root.value("pagesSheets").toObject();
    for (auto it = sheets.begin(); it != sheets.end(); ++it)
        registerUserTemplate(it.key().toInt(), QByteArray::fromBase64(it.value().toString().toLatin1()));
    return root;
}

QVector<QVector<DecodedImage>> decodePageImages(const QJsonArray& pages) {
    struct Task {
        QJsonValue png;
        DecodedImage* out;
    };
    QVector<QVector<DecodedImage>> result(pages.size());
    std::vector<Task> tasks;
    for (qsizetype p = 0; p < pages.size(); ++p) {
        const QJsonArray images = pages.at(p).toObject().value("images").toArray();
        result[p].resize(images.size());
        for (qsizetype i = 0; i < images.size(); ++i) {
            const QJsonValue png = images.at(i).toObject().value("png");
            if (png.isString())
                tasks.push_back({png, &result[p][i]});
        }
    }
    std::atomic_size_t next{0};
    const auto work = [&] {
        for (size_t i = next++; i < tasks.size(); i = next++) {
            DecodedImage& out = *tasks[i].out;
            out.png = bytesFromBase64Json(tasks[i].png);
            out.image = QImage::fromData(out.png, "PNG");
        }
    };
    const size_t helpers = std::min<size_t>(tasks.size(), std::clamp(QThread::idealThreadCount(), 1, 4));
    std::vector<std::future<void>> running;
    try {
        for (size_t i = 1; i < helpers; ++i)
            running.push_back(std::async(std::launch::async, work));
    } catch (const std::system_error&) {
        // Sin hilos disponibles: este mismo termina el trabajo.
    }
    work();
    for (auto& helper : running)
        helper.get();
    return result;
}

PageData deserializePage(const QJsonObject& root,
                         const QVector<DecodedImage>& decodedImages) {
    QVector<Stroke> loaded;
    for (const auto& value : root.value("strokes").toArray()) {
        if (!value.isObject())
            continue;
        const auto o = value.toObject();
        Stroke s;
        const int tool = o.value("tool").toInt(-1);
        const int pattern = o.value("linePattern").toInt(int(LinePattern::Solid));
        if (tool < 0 || tool > int(ToolType::Highlighter)
            || pattern < 0 || pattern > int(LinePattern::Dimension)) {
            continue;
        }
        const int profile = o.value("pressureProfile").toInt(int(PressureProfile::Light));
        if (profile < int(PressureProfile::Light) || profile > int(PressureProfile::Custom))
            continue;
        s.pressureProfile = PressureProfile(profile);
        if (s.pressureProfile == PressureProfile::Custom) {
            if (const auto curve = pressureCurveFromJson(o.value("pressureCurve")))
                s.pressureCurve = *curve;
            else
                s.pressureProfile = PressureProfile::Light; // Custom sin curva válida
        }
        s.pressureSensitivity = std::clamp(o.value("pressureSensitivity").toDouble(0.5), 0.0, 1.0);
        s.downstrokeContrast = o.value("downstrokeContrast").toBool(false);
        s.fluid = o.value("fluid").toBool(false);
        s.tool = ToolType(tool);
        s.linePattern = LinePattern(pattern);
        s.id = o.value("id").toString();
        s.groupId = o.value("groupId").toString();
        s.step = std::max(0, o.value("step").toInt());
        s.layerId = o.value("layerId").toString();
        if (s.tool == ToolType::Ballpoint) {
            s.tool = ToolType::Pen;
            s.tipStyle = int(PenTip::Ballpoint);
        } else {
            const int maxTip = (s.tool == ToolType::Highlighter) ? 2 : int(PenTip::Count) - 1;
            s.tipStyle = std::clamp(o.value("tipStyle").toInt(s.tool == ToolType::Pen ? 1 : 0),
                                    0, maxTip);
        }
        if (s.id.isEmpty())
            s.id = freshId();
        s.color = QColor(o.value("color").toString());
        s.size = o.value("size").toDouble(2.6);
        s.opacity = o.value("opacity").toDouble(1.0);
        if (!s.color.isValid() || !isFinite(s.size) || s.size <= 0 || s.size > 200 || !isFinite(s.opacity))
            continue;
        s.opacity = std::clamp(s.opacity, 0.0, 1.0);
        s.hasHardwarePressure = o.value("hasHardwarePressure").toBool();
        bool valid = true;
        for (const auto& pv : o.value("points").toArray()) {
            const auto p = pv.toArray();
            if (p.size() != 4 && p.size() != 6) {
                valid = false;
                break;
            }
            for (const auto& n : p) {
                if (!n.isDouble() || !isFinite(n.toDouble()))
                    valid = false;
            }
            if (!valid)
                break;
            const double stamp = p[3].toDouble();
            if (std::abs(stamp) > 9e15) {
                valid = false;
                break;
            }
            s.points.append({p[0].toDouble(), p[1].toDouble(), std::clamp(p[2].toDouble(), 0.0, 1.0),
                             qint64(stamp), p.size() == 6 ? std::clamp(p[4].toDouble(), -60.0, 60.0) : 0.0,
                             p.size() == 6 ? std::clamp(p[5].toDouble(), -60.0, 60.0) : 0.0});
        }
        if (s.tool == ToolType::Highlighter) {
            for (const auto& start : o.value("contours").toArray())
                s.contours.append(start.toInt(-1));
            for (qsizetype i = 0; i < s.contours.size(); ++i) {
                const qsizetype end = i + 1 < s.contours.size() ? s.contours[i + 1] : s.points.size();
                if (s.contours[0] != 0 || end - s.contours[i] < 3)
                    valid = false;
            }
        }
        if (valid && !s.points.isEmpty()) {
            s.bounds = computeBounds(s.points, strokeBoundsPadding(s));
            loaded.append(s);
        }
    }
    QVector<ShapeItem> loadedShapes;
    for (const auto& value : root.value("shapes").toArray()) {
        if (!value.isObject())
            continue;
        const auto o = value.toObject();
        const int kind = o.value("kind").toInt(-1);
        const int pattern = o.value("linePattern").toInt(0);
        if (kind < 0 || kind > int(ShapeKind::AngleMarker)
            || pattern < 0 || pattern > int(LinePattern::Dimension)) {
            continue;
        }
        ShapeItem shape;
        shape.kind = ShapeKind(kind);
        shape.linePattern = LinePattern(pattern);
        shape.locked = o.value("locked").toBool(false);
        shape.baseLayer = o.value("baseLayer").toBool(false);
        shape.layerId = o.value("layerId").toString();
        shape.lineEnding = LineEnding(std::clamp(o.value("lineEnding").toInt(), 0, 2));
        if (shape.linePattern == LinePattern::Arrow || shape.linePattern == LinePattern::DoubleArrow) {
            shape.lineEnding = (shape.linePattern == LinePattern::Arrow)
                                 ? LineEnding::Arrow
                                 : LineEnding::DoubleArrow;
            shape.linePattern = LinePattern::Solid;
        }
        shape.label = o.value("label").toString().left(512);
        shape.solidKind = std::clamp(o.value("solidKind").toInt(0), 0, kLastSolidKind);
        shape.dimensionGap = o.value("dimensionGap").toDouble(-1.0);
        shape.shapeVariant = o.value("shapeVariant").toInt(-1);
        shape.fromShapeTool = o.value("fromShapeTool").toBool(false);
        if (const QString fc = o.value("fillColor").toString(); !fc.isEmpty()) {
            const QColor parsed(fc);
            if (parsed.isValid())
                shape.fillColor = parsed;
        }
        const double fo = o.value("fillOpacity").toDouble(0.22);
        shape.fillOpacity = isFinite(fo) ? std::clamp(fo, 0.05, 1.0) : 0.22;
        shape.id = o.value("id").toString();
        if (shape.id.isEmpty())
            shape.id = freshId();
        shape.groupId = o.value("groupId").toString();
        shape.step = std::max(0, o.value("step").toInt());
        shape.color = QColor(o.value("color").toString());
        shape.size = o.value("size").toDouble(2.6);
        shape.opacity = o.value("opacity").toDouble(1);
        if (!shape.color.isValid() || !isFinite(shape.size) || shape.size <= 0
            || shape.size > 200 || !isFinite(shape.opacity)) {
            continue;
        }
        shape.opacity = std::clamp(shape.opacity, 0.0, 1.0);
        shape.closed = o.value("closed").toBool();
        bool valid = true;
        for (const auto& vertex : o.value("vertices").toArray()) {
            const auto a = vertex.toArray();
            if (a.size() != 2 || !a[0].isDouble() || !a[1].isDouble()
                || !isFinite(a[0].toDouble()) || !isFinite(a[1].toDouble())) {
                valid = false;
                break;
            }
            shape.vertices.append({a[0].toDouble(), a[1].toDouble()});
        }
        const bool threeVertices = shape.kind == ShapeKind::Triangle || shape.kind == ShapeKind::Radical
            || shape.kind == ShapeKind::Curve || shape.kind == ShapeKind::RightAngle
            || shape.kind == ShapeKind::Arc || shape.kind == ShapeKind::Sector
            || shape.kind == ShapeKind::AngleMarker;
        const qsizetype expected = threeVertices ? 3 : 2;
        if (!valid)
            continue;
        if (shape.kind == ShapeKind::ShadedRegion) {
            const int shade = o.value("shadePattern").toInt(0);
            if (shade < int(ShadePattern::Soft) || shade > int(ShadePattern::Grid) || !shape.closed)
                continue;
            int previous = 0;
            for (const auto& offset : o.value("shadeContourStarts").toArray()) {
                const int start = offset.toInt(-1);
                if (start <= previous || start >= shape.vertices.size()) {
                    valid = false;
                    break;
                }
                const int count = start - previous;
                if (count < 7 || (count - 1) % 3 != 0) {
                    valid = false;
                    break;
                }
                shape.shadeContourStarts.append(start);
                previous = start;
            }
            const auto lastCount = shape.vertices.size() - previous;
            if (!valid || lastCount < 7 || (lastCount - 1) % 3 != 0)
                continue;
            shape.shadePattern = ShadePattern(shade);
            shape.shadeLayer = std::clamp(o.value("shadeLayer").toInt(0), 0, 2);
            const auto boundary = o.value("shadeBoundary").toObject();
            const auto probe = o.value("shadeProbe").toArray();
            if (probe.size() == 2 && probe[0].isDouble() && probe[1].isDouble()
                && isFinite(probe[0].toDouble()) && isFinite(probe[1].toDouble())) {
                for (auto it = boundary.constBegin(); it != boundary.constEnd(); ++it) {
                    const int side = it.value().toInt();
                    if (!it.key().isEmpty() && side >= 1 && side <= 3)
                        shape.shadeBoundary.insert(it.key(), side);
                }
                shape.shadeProbe = {probe[0].toDouble(), probe[1].toDouble()};
                shape.shadeVisible = o.value("shadeVisible").toBool(true);
            }
        } else if (shape.vertices.size() < expected
                   || (shape.kind != ShapeKind::Polyline && shape.vertices.size() != expected)) {
            continue;
        }
        const auto links = o.value("attachments");
        shape.attachmentsKnown = links.isArray();
        for (const auto& link : links.toArray()) {
            const auto fields = link.toArray();
            if (fields.size() != 4 || !fields[3].isDouble())
                continue;
            const int vertex = fields[0].toInt(-1);
            const int edge = fields[2].toInt(-4);
            const auto target = fields[1].toString();
            const double position = fields[3].toDouble();
            const bool validVertex = vertex == 0 || vertex == shape.vertices.size() - 1
                                  || (shape.kind == ShapeKind::AngleMarker
                                      && vertex >= 0 && vertex < shape.vertices.size());
            if (validVertex && !target.isEmpty() && target != shape.id
                && edge >= -3 && isFinite(position) && (edge == -2 || (position >= 0 && position <= 1))) {
                shape.attachments.append({vertex, target, edge, position});
            }
        }
        if (shape.kind == ShapeKind::Radical)
            shape.vertices[2].setY(shape.vertices[1].y());
        shape.bounds = computeShapeBounds(shape);
        loadedShapes.append(shape);
    }
    QVector<ImageItem> loadedImages;
    const QJsonArray imageArray = root.value("images").toArray();
    for (qsizetype index = 0; index < imageArray.size(); ++index) {
        const auto o = imageArray.at(index).toObject();
        const auto r = o.value("rect").toArray();
        if (r.size() != 4)
            continue;
        bool valid = true;
        for (const auto& number : r) {
            if (!number.isDouble() || !isFinite(number.toDouble()))
                valid = false;
        }
        if (!valid || r[2].toDouble() <= 0 || r[3].toDouble() <= 0)
            continue;
        ImageItem image;
        image.id = o.value("id").toString();
        if (image.id.isEmpty())
            image.id = freshId();
        image.rect = QRectF(r[0].toDouble(), r[1].toDouble(), r[2].toDouble(), r[3].toDouble());
        image.isPdfPage = o.value("isPdfPage").toBool();
        if (!image.isPdfPage)
            image.groupId = o.value("groupId").toString();
        image.step = std::max(0, o.value("step").toInt());
        image.locked = o.value("locked").toBool();
        image.baseLayer = o.value("baseLayer").toBool(false);
        image.layerId = o.value("layerId").toString();
        image.opacity = std::clamp(o.value("opacity").toDouble(1.0), 0.05, 1.0);
        image.pdfSourcePath = o.value("pdfSourcePath").toString();
        image.pdfPageIndex = o.value("pdfPageIndex").toInt(-1);
        if (index < decodedImages.size()) {
            image.image = decodedImages.at(index).image;
            image.pngBytes = decodedImages.at(index).png;
            image.pngKey = image.image.cacheKey();
        } else {
            image.image = QImage::fromData(bytesFromBase64Json(o.value("png")), "PNG");
        }
        if (const QByteArray animated = bytesFromBase64Json(o.value("animatedData")); !animated.isEmpty()) {
            image.animatedBytes = animated;
            image.animatedPaused = o.value("animatedPaused").toBool(false);
            if (image.image.isNull())
                image.image = QImage::fromData(image.animatedBytes);
        }
        image.isSticker = o.value("isSticker").toBool(false);
        image.stickerSourcePath = o.value("stickerSourcePath").toString();
        image.flippedH = o.value("flippedH").toBool(false);
        image.rounded = o.value("rounded").toBool(false);
        const double rot = o.value("rotationDeg").toDouble(0.0);
        image.rotationDeg = isFinite(rot) ? rot : 0.0;
        const bool hasLinkedPdfRef = image.isPdfPage && image.pdfPageIndex >= 0
            && !image.pdfSourcePath.isEmpty();
        if (hasLinkedPdfRef) {
            // Carga diferida: no rasterizar todas las páginas del PDF al abrir; PdfPageCache
            // renderiza bajo demanda la página visible a escala 1:1 (y si falta el archivo,
            // se conserva la referencia para no perder la página en el autoguardado).
            if (QFileInfo::exists(image.pdfSourcePath))
                keepPdf(image.pdfSourcePath);
            else if (const QString kept = keptPdf(image.pdfSourcePath); !kept.isEmpty())
                image.pdfSourcePath = kept;
            loadedImages.append(image);
        } else if (!image.image.isNull()) {
            loadedImages.append(image);
        }
    }
    QVector<TextItem> loadedTexts;
    for (const auto& value : root.value("texts").toArray()) {
        const auto o = value.toObject();
        const auto pos = o.value("pos").toArray();
        if (pos.size() != 2 || !pos[0].isDouble() || !pos[1].isDouble()
            || !isFinite(pos[0].toDouble()) || !isFinite(pos[1].toDouble())) {
            continue;
        }
        TextItem item;
        item.id = o.value("id").toString();
        if (item.id.isEmpty())
            item.id = freshId();
        item.groupId = o.value("groupId").toString();
        item.step = std::max(0, o.value("step").toInt());
        item.locked = o.value("locked").toBool();
        item.pos = {pos[0].toDouble(), pos[1].toDouble()};
        item.text = o.value("text").toString();
        item.color = QColor(o.value("color").toString());
        item.fontSize = o.value("fontSize").toDouble(22);
        item.fontFamilyIndex = std::clamp(o.value("fontFamily").toInt(0), 0, int(bundledFonts().size()) - 1);
        item.bold = o.value("bold").toBool(false);
        item.italic = o.value("italic").toBool(false);
        item.baseLayer = o.value("baseLayer").toBool(false);
        item.layerId = o.value("layerId").toString();
        const double wrap = o.value("wrapWidth").toDouble(0.0);
        item.wrapWidth = isFinite(wrap) && wrap > 0.0 ? std::clamp(wrap, 1.0, 40000.0) : 0.0;
        const double rotation = o.value("rot").toDouble(0.0);
        item.rotationDeg = isFinite(rotation) ? std::clamp(rotation, -3600.0, 3600.0) : 0.0;
        const double lineHeight = o.value("lh").toDouble(1.22);
        item.lineHeight = isFinite(lineHeight) ? std::clamp(lineHeight, 0.7, 3.0) : 1.22;
        const double letterSpacing = o.value("ls").toDouble(0.0);
        item.letterSpacing = isFinite(letterSpacing) ? std::clamp(letterSpacing, -50.0, 100.0) : 0.0;
        const int align = o.value("align").toInt(int(TextAlign::Left));
        item.align = (align >= 0 && align <= int(TextAlign::Right))
                   ? TextAlign(align) : TextAlign::Left;
        const int listKind = o.value("list").toInt(int(TextListKind::None));
        item.listKind = (listKind >= 0 && listKind <= int(TextListKind::Numbered))
                      ? TextListKind(listKind) : TextListKind::None;
        const int effect = o.value("fx").toInt(int(TextEffect::None));
        item.effect = (effect >= 0 && effect <= int(TextEffect::Pill))
                    ? TextEffect(effect) : TextEffect::None;
        const QColor effectColor(o.value("fxColor").toString());
        if (effectColor.isValid())
            item.effectColor = effectColor;
        item.isLatex = o.value("latex").toBool(false);
        item.isCalcResult = o.value("calcResult").toBool(false);
        if (item.isCalcResult) {
            for (const auto& sidVal : o.value("calcSources").toArray()) {
                const QString sid = sidVal.toString();
                if (!sid.isEmpty())
                    item.calcSourceStrokeIds.append(sid);
            }
        }
        if (item.text.trimmed().isEmpty() || !item.color.isValid() || !isFinite(item.fontSize)
            || item.fontSize < 0.25 || item.fontSize > 1000) {
            continue;
        }
        item.bounds = textBounds(item);
        loadedTexts.append(item);
    }
    initializeShapeLinks(loadedShapes);
    const auto view = root.value("viewport").toObject();
    const double x = view.value("x").toDouble();
    const double y = view.value("y").toDouble();
    const double zoom = view.value("zoom").toDouble(1);
    Viewport viewport;
    if (isFinite(x) && isFinite(y) && isFinite(zoom))
        viewport = {x, y, std::clamp(zoom, 0.2, 20.0)};
    std::optional<BackgroundTemplate> background;
    const int storedBackground = root.value("pageBackground").toInt(-1);
    if (isValidBackground(storedBackground)) {
        background = BackgroundTemplate(storedBackground);
    }
    std::optional<PageBackdrop> backdrop;
    const auto bgObject = root.value("backdrop").toObject();
    if (!bgObject.isEmpty()) {
        const QColor solid(bgObject.value("solid").toString());
        if (solid.isValid()) {
            PageBackdrop value;
            value.solidColor = solid;
            const QColor end(bgObject.value("end").toString());
            if (end.isValid())
                value.gradientEndColor = end;
            const double angle = bgObject.value("angle").toDouble(135.0);
            if (isFinite(angle))
                value.gradientAngleDeg = angle;
            backdrop = value;
        }
    }
    const QString title = root.value("title").toString().trimmed().left(120);
    const QString pageId = root.value("pageId").toString();
    const QString notesSourcePageId = root.value("notesSourcePageId").toString();
    QVector<NoteAnchor> loadedAnchors;
    for (const auto& itemVal : root.value("noteAnchors").toArray()) {
        const auto o = itemVal.toObject();
        const auto r = o.value("rect").toArray();
        if (r.size() != 4 || !r[0].isDouble() || !r[1].isDouble() || !r[2].isDouble() || !r[3].isDouble())
            continue;
        NoteAnchor na;
        na.id = o.value("id").toString();
        if (na.id.isEmpty())
            na.id = freshId();
        na.number = std::max(1, o.value("number").toInt(1));
        na.rect = QRectF(r[0].toDouble(), r[1].toDouble(), r[2].toDouble(), r[3].toDouble());
        na.targetPageId = o.value("targetPageId").toString();
        na.targetAnchorId = o.value("targetAnchorId").toString();
        const QColor c(o.value("color").toString());
        na.color = c.isValid() ? c : QColor("#3B82F6");
        na.isReturn = o.value("isReturn").toBool(false);
        na.label = o.value("label").toString();
        loadedAnchors.append(std::move(na));
    }
    PageData outPage;
    outPage.strokes = std::move(loaded);
    outPage.shapes = std::move(loadedShapes);
    outPage.images = std::move(loadedImages);
    outPage.texts = std::move(loadedTexts);
    outPage.viewport = viewport;
    outPage.background = background;
    outPage.backdrop = backdrop;
    // Antes una página marcada se guardaba con ese nombre.
    const bool oldMark = title == QLatin1String("Marcador");
    outPage.title = oldMark ? QString() : title;
    outPage.marked = oldMark || root.value("marked").toBool(false);
    outPage.id = pageId;
    outPage.noteAnchors = std::move(loadedAnchors);
    outPage.notesSourcePageId = notesSourcePageId;
    for (const auto& lv : root.value("layers").toArray()) {
        if (!lv.isObject())
            continue;
        const QJsonObject lo = lv.toObject();
        PageLayer layer;
        layer.id = lo.value("id").toString();
        if (layer.id.isEmpty())
            layer.id = freshId();
        layer.name = lo.value("name").toString();
        if (layer.name.trimmed().isEmpty())
            layer.name = QStringLiteral("Capa %1").arg(outPage.layers.size() + 1);
        layer.visible = lo.value("visible").toBool(true);
        layer.locked = lo.value("locked").toBool(false);
        const double op = lo.value("opacity").toDouble(1.0);
        layer.opacity = isFinite(op) ? std::clamp(op, 0.05, 1.0) : 1.0;
        outPage.layers.append(std::move(layer));
    }
    for (const auto& value : root.value("scenes").toArray()) {
        const auto r = value.toArray();
        if (r.size() != 4 || !std::all_of(r.begin(), r.end(), [](const QJsonValue& v) { return v.isDouble() && isFinite(v.toDouble()); }))
            continue;
        const QRectF scene(r[0].toDouble(), r[1].toDouble(), r[2].toDouble(), r[3].toDouble());
        if (scene.width() > 1.0 && scene.height() > 1.0)
            outPage.scenes.append(scene);
    }
    outPage.activeLayerId = root.value("activeLayerId").toString();
    const auto nsr = root.value("notesSheetRect").toArray();
    if (nsr.size() == 4 && nsr[0].isDouble() && nsr[1].isDouble()
        && nsr[2].isDouble() && nsr[3].isDouble()) {
        const QRectF r(nsr[0].toDouble(), nsr[1].toDouble(), nsr[2].toDouble(), nsr[3].toDouble());
        if (r.width() > 1.0 && r.height() > 1.0 && isFinite(r.width()) && isFinite(r.height()))
            outPage.notesSheetRect = r;
    }
    return outPage;
}

QImage renderPageThumbnail(const PageData& page, ThemeId themeId,
                           BackgroundTemplate fallbackTpl, PageFormat pageFormat,
                           const QSize& size, double templateScale,
                           const QColor& customBackground) {
    if (size.width() <= 0 || size.height() <= 0)
        return {};
    QImage image(size * 2, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(2.0);
    const auto theme = effectiveThemeConfig(themeId, customBackground);
    image.fill(theme.background);

    const auto& strokes = page.strokes;
    const auto& shapes = page.shapes;
    const auto& images = page.images;
    const auto& texts = page.texts;
    QRectF bounds = !page.notesSheetRect.isEmpty()
        ? page.notesSheetRect
        : sheetRectForPageFormat(pageFormat);
    bool hasPdfPage = false;
    for (const auto& item : images) {
        if (item.isPdfPage && !item.rect.isEmpty()) {
            hasPdfPage = true;
            bounds = item.rect;
            break;
        }
    }
    QVector<QRectF> itemRects;
    itemRects.reserve(images.size() + strokes.size() + shapes.size() + texts.size());
    for (const auto& item : images) {
        if (!item.rect.isEmpty() && isFinite(item.rect.left()) && isFinite(item.rect.top()))
            itemRects.append(item.rect);
    }
    for (const auto& item : strokes) {
        if (!item.bounds.isEmpty() && isFinite(item.bounds.left()) && isFinite(item.bounds.top()))
            itemRects.append(item.bounds);
    }
    for (const auto& item : shapes) {
        if (!item.bounds.isEmpty() && isFinite(item.bounds.left()) && isFinite(item.bounds.top()))
            itemRects.append(item.bounds);
    }
    for (const auto& item : texts) {
        if (!item.bounds.isEmpty() && isFinite(item.bounds.left()) && isFinite(item.bounds.top()))
            itemRects.append(item.bounds);
    }
    if (!hasPdfPage) {
        for (const QRectF& r : itemRects)
            bounds = bounds.united(r);
    }
    const bool infiniteSheet = !hasPdfPage && page.notesSheetRect.isEmpty()
                               && sheetRectForPageFormat(pageFormat).isEmpty();
    if (bounds.isEmpty() || !isFinite(bounds.left()) || !isFinite(bounds.top())
        || !isFinite(bounds.width()) || !isFinite(bounds.height())) {
        bounds = QRectF(0, 0, 1000, 700);
    } else if (infiniteSheet) {
        // Si una pizarra infinita tiene un elemento aislado muy lejos del núcleo de notas,
        // encuadrar la zona densa alrededor de la mediana para que la miniatura sea legible.
        if ((bounds.width() > 1400.0 || bounds.height() > 1050.0) && itemRects.size() >= 3) {
            QVector<double> xs;
            QVector<double> ys;
            xs.reserve(itemRects.size());
            ys.reserve(itemRects.size());
            for (const QRectF& r : itemRects) {
                xs.append(r.center().x());
                ys.append(r.center().y());
            }
            const auto midIdx = xs.size() / 2;
            std::nth_element(xs.begin(), xs.begin() + midIdx, xs.end());
            std::nth_element(ys.begin(), ys.begin() + midIdx, ys.end());
            const QPointF medCenter(xs[midIdx], ys[midIdx]);
            QRectF denseBounds;
            int denseCount = 0;
            for (const QRectF& r : itemRects) {
                if (std::abs(r.center().x() - medCenter.x()) <= 680.0
                    && std::abs(r.center().y() - medCenter.y()) <= 520.0) {
                    denseBounds = denseBounds.united(r);
                    ++denseCount;
                }
            }
            if (denseCount * 5 >= itemRects.size() * 2 && !denseBounds.isEmpty())
                bounds = denseBounds;
        }
        bounds = bounds.adjusted(-28, -28, 28, 28);
        if (bounds.width() < 260.0) {
            const double pad = (260.0 - bounds.width()) * 0.5;
            bounds.adjust(-pad, 0, pad, 0);
        }
        if (bounds.height() < 195.0) {
            const double pad = (195.0 - bounds.height()) * 0.5;
            bounds.adjust(0, -pad, 0, pad);
        }
    } else if (sheetRectForPageFormat(pageFormat).isEmpty()) {
        bounds = bounds.adjusted(-28, -28, 28, 28);
    }

    const double zoom = std::min((size.width() - 8.0) / std::max(1.0, bounds.width()),
                                 (size.height() - 8.0) / std::max(1.0, bounds.height()));
    if (!isFinite(zoom) || zoom <= 0.0)
        return image;

    // El doble de píxeles va en la escala del pintor: la tinta calcula con ella su grosor mínimo.
    image.setDevicePixelRatio(1.0);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    painter.scale(2.0, 2.0);
    painter.translate(size.width() / 2.0, size.height() / 2.0);
    painter.scale(zoom, zoom);
    painter.translate(-bounds.center());

    const QRectF visibleWorld(bounds.center().x() - size.width() / (2.0 * zoom),
                              bounds.center().y() - size.height() / (2.0 * zoom),
                              size.width() / zoom, size.height() / zoom);
    const QRectF sheet = sheetRectForPageFormat(pageFormat);
    const bool hasBackdrop = page.backdrop && page.backdrop->isValid();
    const ThemeConfig pageTheme = hasBackdrop ? effectiveThemeConfig(themeId, page.backdrop->solidColor) : theme;
    const bool lightHlBg = !pageTheme.isDark || hasPdfPage;
    if (hasBackdrop) {
        painter.save();
        painter.setClipRect(sheet.isEmpty() ? visibleWorld : sheet, Qt::IntersectClip);
        drawPageBackdrop(painter, sheet.isEmpty() ? visibleWorld : sheet, *page.backdrop);
        painter.restore();
    }
    painter.save();
    // En pequeño la trama se ve más cerrada y se atenúa; a tamaño real, o si es una lámina, va entera.
    const BackgroundTemplate tpl = page.background.value_or(fallbackTpl);
    painter.setOpacity(zoom >= 0.5 || isPageTemplate(tpl) ? 1.0 : 0.42);
    drawBackgroundTemplate(painter, tpl, pageTheme,
                           Viewport{0, 0, zoom}, visibleWorld, templateScale, sheet);
    painter.restore();
    const auto drawThumbPdf = [&](const ImageItem& item) {
        QImage pixels = item.image;
        if (pixels.isNull() && item.isPdfPage && item.pdfPageIndex >= 0
            && !item.pdfSourcePath.isEmpty() && item.rect.width() > 0.0 && item.rect.height() > 0.0) {
            const QSize thumbPx(
                std::clamp(int(std::ceil(item.rect.width() * zoom * 2.0)), 16, 1024),
                std::clamp(int(std::ceil(item.rect.height() * zoom * 2.0)), 16, 1024));
            pixels = PdfPageCache::renderSync(item.pdfSourcePath, item.pdfPageIndex, thumbPx);
        }
        if (!pixels.isNull())
            drawImageItem(painter, item, pixels);
    };
    const bool singlePlainLayer = page.layers.isEmpty()
        || (page.layers.size() == 1 && page.layers.first().visible && page.layers.first().opacity >= 0.999);
    if (singlePlainLayer) {
        for (bool pdf : {true, false}) {
            for (const auto& item : images) {
                if (item.isPdfPage != pdf)
                    continue;
                drawThumbPdf(item);
            }
        }
        for (const auto& shape : shapes) {
            if (shape.kind == ShapeKind::ShadedRegion)
                drawShape(painter, shape);
        }
        for (const auto& stroke : strokes) {
            if (stroke.tool == ToolType::Highlighter)
                drawStroke(painter, stroke, lightHlBg);
        }
        for (const auto& shape : shapes) {
            if (shape.kind != ShapeKind::ShadedRegion)
                drawShape(painter, shape);
        }
        for (const auto& stroke : strokes) {
            if (stroke.tool != ToolType::Highlighter)
                drawStroke(painter, stroke, lightHlBg);
        }
        for (const auto& item : texts)
            drawTextItem(painter, item);
    } else {
        for (const auto& item : images) {
            if (item.isPdfPage)
                drawThumbPdf(item);
        }
        const QString baseId = page.layers.first().id;
        auto belongsTo = [&](const QString& rawId, const QString& layerId) {
            if (rawId == layerId)
                return true;
            if (layerId == baseId) {
                return rawId.isEmpty() || std::none_of(page.layers.cbegin(), page.layers.cend(),
                                                       [&](const PageLayer& l) { return l.id == rawId; });
            }
            return false;
        };
        for (const auto& layer : page.layers) {
            if (!layer.visible)
                continue;
            painter.save();
            painter.setOpacity(painter.opacity() * std::clamp(layer.opacity, 0.05, 1.0));
            for (const auto& item : images)
                if (!item.isPdfPage && belongsTo(item.layerId, layer.id))
                    drawThumbPdf(item);
            for (const auto& shape : shapes)
                if (shape.kind == ShapeKind::ShadedRegion && belongsTo(shape.layerId, layer.id))
                    drawShape(painter, shape);
            for (const auto& stroke : strokes)
                if (stroke.tool == ToolType::Highlighter && belongsTo(stroke.layerId, layer.id))
                    drawStroke(painter, stroke, lightHlBg);
            for (const auto& shape : shapes)
                if (shape.kind != ShapeKind::ShadedRegion && belongsTo(shape.layerId, layer.id))
                    drawShape(painter, shape);
            for (const auto& stroke : strokes)
                if (stroke.tool != ToolType::Highlighter && belongsTo(stroke.layerId, layer.id))
                    drawStroke(painter, stroke, lightHlBg);
            for (const auto& item : texts)
                if (belongsTo(item.layerId, layer.id))
                    drawTextItem(painter, item);
            painter.restore();
        }
    }
    painter.end();
    image.setDevicePixelRatio(2.0);
    return image;
}

QString coverThumbnailPath(const QString& notebookPath) {
    waitForCoverThumbnails();
    return coverThumbnailFile(notebookPath);
}

QSize coverThumbSize(PageFormat format, const PageData& page) {
    // Misma proporción que la tarjeta de Inicio: si no coincide, se recorta lo escrito.
    const auto pdf = std::find_if(page.images.cbegin(), page.images.cend(),
                                  [](const ImageItem& item) { return item.isPdfPage; });
    if (pdf != page.images.cend())
        return pdf->rect.width() > pdf->rect.height() ? QSize(228, 140) : QSize(150, 196);
    if (format == PageFormat::Infinite)
        return {228, 160};
    if (format == PageFormat::Square)
        return {151, 164};
    const QRectF sheet = sheetRectForPageFormat(format);
    return sheet.width() > sheet.height() ? QSize(215, 160) : QSize(139, 200);
}

void saveCoverThumbnail(const QString& notebookPath, const QImage& thumbnail) {
    if (notebookPath.isEmpty())
        return;
    waitForCoverThumbnails();
    QMutexLocker locker(&coverThumbMutex());
    saveCoverThumbnailUnlocked(notebookPath, thumbnail);
}

void queueCoverThumbnail(const QString& notebookPath, PageData firstPage, ThemeId themeId,
                         BackgroundTemplate fallbackTpl, PageFormat pageFormat,
                         double templateScale, const QColor& customBackground) {
    if (notebookPath.isEmpty())
        return;
    // Copia propia de los trazos: dibujar rellena su caché mutable, que la interfaz también usa.
    for (Stroke& stroke : firstPage.strokes) {
        stroke.cachedPath = QPainterPath();
        stroke.cachedShapeHash = 0;
    }
    quint64 ticket = 0;
    {
        QMutexLocker locker(&coverRequests().mutex);
        ticket = ++coverRequests().counter;
        coverRequests().latest.insert(notebookPath, ticket);
    }
    coverPool().start([=, page = std::move(firstPage)] {
        {
            QMutexLocker locker(&coverRequests().mutex);
            if (coverRequests().latest.value(notebookPath) != ticket)
                return;
            coverRequests().latest.remove(notebookPath);
        }
        const QImage thumb = pageHasContent(page)
            ? renderPageThumbnail(page, themeId, fallbackTpl, pageFormat, coverThumbSize(pageFormat, page),
                                  clampTemplateScale(templateScale), customBackground)
            : QImage();
        QMutexLocker locker(&coverThumbMutex());
        saveCoverThumbnailUnlocked(notebookPath, thumb);
    });
}

void queueCoverThumbnailStillValid(const QString& notebookPath) {
    if (notebookPath.isEmpty())
        return;
    coverPool().start([notebookPath] {
        QMutexLocker locker(&coverThumbMutex());
        QFile thumb(coverThumbnailFile(notebookPath));
        if (thumb.exists() && thumb.open(QIODevice::ReadWrite))
            thumb.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
    });
}

void waitForCoverThumbnails() {
    coverPool().waitForDone();
}

void updateCoverThumbnailForPages(const QString& notebookPath, const QVector<PageData>& pages,
                                  ThemeId themeId, BackgroundTemplate fallbackTpl,
                                  PageFormat pageFormat, double templateScale,
                                  const QColor& customBackground) {
    if (notebookPath.isEmpty())
        return;
    if (pages.isEmpty() || !pageHasContent(pages.first())) {
        saveCoverThumbnail(notebookPath, QImage());
        return;
    }
    const QImage thumb = renderPageThumbnail(pages.first(), themeId, fallbackTpl,
                                             pageFormat, coverThumbSize(pageFormat, pages.first()),
                                             clampTemplateScale(templateScale),
                                             customBackground);
    saveCoverThumbnail(notebookPath, thumb);
}

void moveCoverThumbnail(const QString& oldNotebookPath, const QString& newNotebookPath) {
    if (oldNotebookPath.isEmpty() || newNotebookPath.isEmpty())
        return;
    waitForCoverThumbnails();
    QMutexLocker locker(&coverThumbMutex());
    const QString oldThumb = coverThumbnailFile(oldNotebookPath);
    const QString newThumb = coverThumbnailFile(newNotebookPath);
    if (QFileInfo::exists(oldThumb)) {
        QDir().mkpath(QFileInfo(newThumb).absolutePath());
        QFile::remove(newThumb);
        QFile::rename(oldThumb, newThumb);
    }
}

void removeCoverThumbnail(const QString& notebookPath) {
    if (notebookPath.isEmpty())
        return;
    waitForCoverThumbnails();
    QMutexLocker locker(&coverThumbMutex());
    QFile::remove(coverThumbnailFile(notebookPath));
}

namespace {
// Lee el documento y dibuja su primera página; vacía si no hay nada que enseñar.
QImage renderCoverFromFile(const QString& notebookPath) {
    const QJsonObject root = loadDocumentFromFile(notebookPath);
    if (root.isEmpty())
        return {};
    const int themeInt = std::clamp(root.value("theme").toInt(0), 0, int(ThemeId::PaperCream));
    const int storedTpl = root.value("template").toInt(int(BackgroundTemplate::Dots));
    const int tplInt = isValidBackground(storedTpl) ? storedTpl : int(BackgroundTemplate::Dots);
    const PageFormat pageFmt = storedPageFormat(root);
    const double tplScale = clampTemplateScale(root.value("templateScale").toDouble(1.0));
    const QString customBgStr = root.value("customBackground").toString();
    const QColor customBg = customBgStr.isEmpty() ? QColor() : QColor(customBgStr);

    QJsonObject firstPageObj = root;
    if (root.value("version").toInt() == 5) {
        const QJsonArray pagesArr = root.value("pages").toArray();
        if (pagesArr.isEmpty() || !pagesArr.first().isObject())
            return {};
        firstPageObj = pagesArr.first().toObject();
    }
    const PageData firstPage = deserializePage(firstPageObj);
    if (!pageHasContent(firstPage))
        return {};
    return renderPageThumbnail(firstPage, static_cast<ThemeId>(themeInt),
                               static_cast<BackgroundTemplate>(tplInt), pageFmt, coverThumbSize(pageFmt, firstPage), tplScale,
                               customBg.isValid() ? customBg : QColor());
}
} // namespace

QImage loadOrGenerateCoverThumbnail(const QString& notebookPath, const QDateTime& notebookModified) {
    if (notebookPath.isEmpty())
        return {};
    waitForCoverThumbnails();
    QMutexLocker locker(&coverThumbMutex());
    if (const QImage cached = readFreshCover(coverThumbnailFile(notebookPath), notebookModified); !cached.isNull())
        return cached;
    const QImage generated = renderCoverFromFile(notebookPath);
    saveCoverThumbnailUnlocked(notebookPath, generated);
    return generated;
}

NotebookFileMeta readNotebookMetadata(const QString& path) {
    NotebookFileMeta meta;
    if (path.isEmpty())
        return meta;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return meta;

    constexpr qint64 kChunk = 4096;
    constexpr qint64 kOverlap = 128;
    const qint64 fileSize = file.size();
    const QString head = QString::fromUtf8(file.read(kChunk + kOverlap));
    if (head.isEmpty())
        return meta;

    QString tail;
    if (fileSize > kChunk) {
        const qint64 tailStart = std::max<qint64>(0, fileSize - kChunk - kOverlap);
        if (file.seek(tailStart))
            tail = QString::fromUtf8(file.read(fileSize - tailStart));
    }

    static const QRegularExpression themeRe(QStringLiteral("\"theme\"\\s*:\\s*(\\d+)"));
    static const QRegularExpression tplRe(QStringLiteral("\"template\"\\s*:\\s*(\\d+)"));
    static const QRegularExpression fmtRe(QStringLiteral("\"pageFormat\"\\s*:\\s*(\\d+)"));
    static const QRegularExpression exactFmtRe(QStringLiteral("\"pageFormatExact\"\\s*:\\s*(\\d+)"));
    static const QRegularExpression docKindRe(QStringLiteral("\"docKind\"\\s*:\\s*(\\d+)"));
    static const QRegularExpression scaleRe(
        QStringLiteral("\"templateScale\"\\s*:\\s*([0-9]+(?:\\.[0-9]+)?)"));
    static const QRegularExpression coverRe(QStringLiteral("\"coverColor\"\\s*:\\s*(-?\\d+)"));
    static const QRegularExpression coverIconRe(QStringLiteral("\"coverIcon\"\\s*:\\s*(\\d+)"));
    static const QRegularExpression coverDesignRe(
        QStringLiteral("\"coverDesign\"\\s*:\\s*\"([a-z0-9_-]{1,24})\""));
    static const QRegularExpression customBgRe(
        QStringLiteral("\"customBackground\"\\s*:\\s*\"(#[0-9A-Fa-f]{6,8})\""));

    auto lastMatchInt = [](const QString& text, const QRegularExpression& re, int& out) -> bool {
        auto it = re.globalMatch(text);
        bool matched = false;
        while (it.hasNext()) {
            const auto match = it.next();
            bool ok = false;
            const int v = match.captured(1).toInt(&ok);
            if (ok) {
                out = v;
                matched = true;
            }
        }
        return matched;
    };
    auto lastMatchDouble = [](const QString& text, const QRegularExpression& re, double& out) -> bool {
        auto it = re.globalMatch(text);
        bool matched = false;
        while (it.hasNext()) {
            const auto match = it.next();
            bool ok = false;
            const double v = match.captured(1).toDouble(&ok);
            if (ok) {
                out = v;
                matched = true;
            }
        }
        return matched;
    };
    auto firstMatchInt = [](const QString& text, const QRegularExpression& re, int& out) -> bool {
        const auto match = re.match(text);
        if (!match.hasMatch())
            return false;
        bool ok = false;
        const int v = match.captured(1).toInt(&ok);
        if (!ok)
            return false;
        out = v;
        return true;
    };

    int val = 0;
    double dval = 1.0;
    bool anyMatched = false;
    if ((!tail.isEmpty() && lastMatchInt(tail, themeRe, val)) || lastMatchInt(head, themeRe, val)) {
        anyMatched = true;
        if (val >= 0 && val <= int(ThemeId::PaperCream))
            meta.themeId = static_cast<ThemeId>(val);
    }
    if ((!tail.isEmpty() && lastMatchInt(tail, tplRe, val)) || lastMatchInt(head, tplRe, val)) {
        anyMatched = true;
        if (isValidBackground(val))
            meta.tpl = static_cast<BackgroundTemplate>(val);
    }
    if ((!tail.isEmpty() && lastMatchDouble(tail, scaleRe, dval)) || lastMatchDouble(head, scaleRe, dval)) {
        anyMatched = true;
        meta.templateScale = clampTemplateScale(dval);
    }
    if (firstMatchInt(head, fmtRe, val) || (!tail.isEmpty() && firstMatchInt(tail, fmtRe, val))) {
        anyMatched = true;
        if (isValidPageFormat(val))
            meta.pageFormat = static_cast<PageFormat>(val);
        if ((firstMatchInt(head, exactFmtRe, val) || (!tail.isEmpty() && firstMatchInt(tail, exactFmtRe, val)))
            && isValidPageFormat(val))
            meta.pageFormat = static_cast<PageFormat>(val);
    }
    if (firstMatchInt(head, docKindRe, val)
        || (!tail.isEmpty() && firstMatchInt(tail, docKindRe, val))) {
        anyMatched = true;
        if (val >= int(DocumentKind::Notebook) && val <= int(DocumentKind::Presentation))
            meta.kind = static_cast<DocumentKind>(val);
    }
    if (firstMatchInt(head, coverRe, val) || (!tail.isEmpty() && firstMatchInt(tail, coverRe, val))) {
        anyMatched = true;
        meta.coverColorIndex = val;
    }
    if (firstMatchInt(head, coverIconRe, val)
        || (!tail.isEmpty() && firstMatchInt(tail, coverIconRe, val))) {
        anyMatched = true;
        meta.coverIconIndex = std::clamp(val, 0, 7);
    }
    const auto matchString = [](const QString& text, const QRegularExpression& re, QString& out) {
        const auto match = re.match(text);
        if (!match.hasMatch())
            return false;
        out = match.captured(1);
        return true;
    };
    QString designId;
    if (matchString(head, coverDesignRe, designId)
        || (!tail.isEmpty() && matchString(tail, coverDesignRe, designId))) {
        anyMatched = true;
        meta.coverDesign = designId;
    }
    auto matchColor = [](const QString& text, const QRegularExpression& re, QColor& out) -> bool {
        const auto match = re.match(text);
        if (!match.hasMatch())
            return false;
        const QColor color(match.captured(1));
        if (!color.isValid())
            return false;
        out = color;
        return true;
    };
    if (matchColor(head, customBgRe, meta.customBackground)
        || (!tail.isEmpty() && matchColor(tail, customBgRe, meta.customBackground))) {
        anyMatched = true;
    }
    meta.found = anyMatched;
    return meta;
}

} // namespace finily
