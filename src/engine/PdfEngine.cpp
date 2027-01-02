#include "PdfEngine.h"
#include "engine/PageLayers.h"
#include "engine/Watermark.h"

#include "GeometryEngine.h"
#include "InkEngine.h"
#include "PdfPageCache.h"
#include "PageBackdrop.h"
#include "TextEngine.h"

#include <QFile>
#include <QHash>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryFile>

#include <algorithm>
#include <cmath>
#include <limits>

namespace finily {

QRectF noteAnchorBadgeRect(const NoteAnchor& anchor) {
    if (anchor.isReturn)
        return anchor.rect;
    const double d = 22.0;
    return QRectF(anchor.rect.right() - d * 0.55, anchor.rect.top() - d * 0.45, d, d);
}

void drawNoteAnchor(QPainter& painter, const NoteAnchor& anchor, bool hovered) {
    if (!anchor.rect.isValid() || anchor.rect.isEmpty())
        return;
    const QColor accent = anchor.color.isValid() ? anchor.color : QColor("#3B82F6");
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    if (anchor.isReturn) {
        // Pastilla "① · ↩ Volver a pág. X" en la hoja de apuntes
        const QRectF r = anchor.rect;
        QColor bg = accent;
        bg.setAlphaF(hovered ? 0.22 : 0.12);
        QColor border = accent;
        border.setAlphaF(hovered ? 0.90 : 0.55);
        painter.setPen(QPen(border, hovered ? 1.6 : 1.1));
        painter.setBrush(bg);
        painter.drawRoundedRect(r, r.height() * 0.5, r.height() * 0.5);

        // Círculo numerado a la izquierda
        const double cd = std::max(14.0, r.height() - 6.0);
        const QRectF circle(r.left() + 3.0, r.center().y() - cd * 0.5, cd, cd);
        painter.setPen(Qt::NoPen);
        painter.setBrush(accent);
        painter.drawEllipse(circle);

        QFont numFont(QStringLiteral("Inter"));
        numFont.setPixelSize(std::max(9, int(std::lround(cd * 0.62))));
        numFont.setWeight(QFont::Bold);
        painter.setFont(numFont);
        painter.setPen(Qt::white);
        painter.drawText(circle, Qt::AlignCenter, QString::number(anchor.number));

        QFont lblFont(QStringLiteral("Inter"));
        lblFont.setPixelSize(std::max(10, int(std::lround(r.height() * 0.46))));
        lblFont.setWeight(QFont::DemiBold);
        painter.setFont(lblFont);
        painter.setPen(accent.darker(135));
        const QString txt = anchor.label.isEmpty() ? QStringLiteral("↩ Volver") : anchor.label;
        painter.drawText(QRectF(circle.right() + 7.0, r.top(), r.right() - circle.right() - 14.0, r.height()),
                         Qt::AlignVCenter | Qt::AlignLeft, txt);
    } else {
        // Una línea fina y seguida; el azul de fondo solo aparece al acercarse
        QColor frameCol = accent;
        frameCol.setAlphaF(hovered ? 0.85 : 0.42);
        painter.setPen(QPen(frameCol, 1.25));
        QColor tint = accent;
        tint.setAlphaF(hovered ? 0.07 : 0.0);
        painter.setBrush(tint);
        painter.drawRoundedRect(anchor.rect, 10.0, 10.0);

        const QRectF badge = noteAnchorBadgeRect(anchor);
        painter.setPen(Qt::NoPen);
        painter.setBrush(hovered ? accent.darker(112) : accent);
        painter.drawEllipse(badge.adjusted(1.0, 1.0, -1.0, -1.0));

        QFont numFont(QStringLiteral("Inter"));
        numFont.setPixelSize(12);
        numFont.setWeight(QFont::Bold);
        painter.setFont(numFont);
        painter.setPen(Qt::white);
        painter.drawText(badge, Qt::AlignCenter, QString::number(anchor.number));
    }
    painter.restore();
}

namespace {

struct PdfExportLink {
    int srcPage = -1;
    QRectF rectPt; // Coordenadas PDF bottom-up en puntos (72 dpi)
    int dstPage = -1;
};

// Lee únicamente un objeto PDF pequeño desde su offset en el archivo (sin cargar el PDF entero en RAM).
QByteArray readPdfObjectAt(QFile& file, qint64 offset, qint64 maxBytes = 65536) {
    if (offset < 0 || offset >= file.size() || !file.seek(offset))
        return {};
    const QByteArray chunk = file.read(maxBytes);
    const qsizetype endIdx = chunk.indexOf("endobj");
    return (endIdx >= 0) ? chunk.left(endIdx + 6) : chunk;
}

// Recolecta recursivamente los IDs ordenados de objetos /Page desde el árbol /Pages (soporta >100 págs).
void collectPageObjectIds(QFile& file, const QHash<int, qint64>& offsets, int nodeObjId,
                          QVector<int>& out, int depth = 0) {
    if (depth > 16 || !offsets.contains(nodeObjId))
        return;
    const QString obj = QString::fromLatin1(readPdfObjectAt(file, offsets.value(nodeObjId), 131072));
    if (obj.isEmpty())
        return;
    static const QRegularExpression kidsRe(QStringLiteral(R"(/Kids\s*\[([^\]]+)\])"));
    const auto m = kidsRe.match(obj);
    if (!m.hasMatch()) {
        // Es un objeto /Page hoja
        if (obj.contains(QStringLiteral("/Type /Page")) && !obj.contains(QStringLiteral("/Type /Pages")))
            out.append(nodeObjId);
        return;
    }
    static const QRegularExpression refRe(QStringLiteral(R"((\d+)\s+0\s+R)"));
    auto it = refRe.globalMatch(m.captured(1));
    while (it.hasNext()) {
        const int childId = it.next().captured(1).toInt();
        const QString childSlice = QString::fromLatin1(readPdfObjectAt(file, offsets.value(childId), 2048));
        if (childSlice.contains(QStringLiteral("/Kids")))
            collectPageObjectIds(file, offsets, childId, out, depth + 1);
        else
            out.append(childId);
    }
}

// Inyecta anotaciones /Link internas estándar mediante actualización incremental PDF (PDF 1.4+).
// Usa búsqueda directa por tabla xref (O(1) en RAM, < 100 KB incluso en PDFs de 500 MB).
bool injectPdfInternalLinks(const QString& filePath, const QVector<PdfExportLink>& links) {
    if (links.isEmpty())
        return true;
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const qint64 fileSize = file.size();
    if (fileSize <= 32)
        return false;

    // 1. Leer solo los últimos 4 KB para encontrar startxref
    const qint64 tailStart = std::max<qint64>(0, fileSize - 4096);
    if (!file.seek(tailStart))
        return false;
    const QString tail = QString::fromLatin1(file.read(fileSize - tailStart));
    static const QRegularExpression xrefRe(QStringLiteral(R"(startxref\s+(\d+))"));
    qint64 prevXref = -1;
    {
        auto it = xrefRe.globalMatch(tail);
        while (it.hasNext())
            prevXref = it.next().captured(1).toLongLong();
    }
    if (prevXref < 0 || prevXref >= fileSize)
        return true;

    // 2. Leer únicamente la tabla xref + trailer (unos pocos KB al final del archivo)
    if (!file.seek(prevXref))
        return false;
    const QByteArray xrefAndTrailer = file.read(fileSize - prevXref);
    const QString xrefStr = QString::fromLatin1(xrefAndTrailer);

    static const QRegularExpression sizeRe(QStringLiteral(R"(/Size\s+(\d+))"));
    static const QRegularExpression rootRe(QStringLiteral(R"(/Root\s+(\d+)\s+0\s+R)"));
    int nextObjId = 0;
    {
        auto it = sizeRe.globalMatch(xrefStr);
        while (it.hasNext())
            nextObjId = it.next().captured(1).toInt();
    }
    int rootObjId = -1;
    {
        auto it = rootRe.globalMatch(xrefStr);
        while (it.hasNext())
            rootObjId = it.next().captured(1).toInt();
    }
    if (nextObjId <= 0 || rootObjId <= 0)
        return true;

    // 3. Parsear offsets de la tabla xref (líneas "OOOOOOOOOO GGGGG n")
    QHash<int, qint64> objOffsets;
    const QList<QByteArray> lines = xrefAndTrailer.split('\n');
    int curObj = -1;
    int remaining = 0;
    for (const QByteArray& rawLine : lines) {
        const QByteArray line = rawLine.trimmed();
        if (line.isEmpty() || line == "xref")
            continue;
        if (line.startsWith("trailer"))
            break;
        if (remaining > 0) {
            if (line.size() >= 18 && line.at(17) == 'n') {
                bool ok = false;
                const qint64 off = line.left(10).toLongLong(&ok);
                if (ok && off >= 0)
                    objOffsets.insert(curObj, off);
            }
            ++curObj;
            --remaining;
        } else {
            const QList<QByteArray> parts = line.split(' ');
            if (parts.size() >= 2) {
                bool ok1 = false, ok2 = false;
                const int first = parts[0].toInt(&ok1);
                const int count = parts[1].toInt(&ok2);
                if (ok1 && ok2 && first >= 0 && count > 0) {
                    curObj = first;
                    remaining = count;
                }
            }
        }
    }
    if (objOffsets.isEmpty())
        return true;

    // 4. Obtener IDs ordenados de objetos /Page desde /Root -> /Pages -> /Kids
    const QString rootSlice = QString::fromLatin1(readPdfObjectAt(file, objOffsets.value(rootObjId, -1), 4096));
    static const QRegularExpression pagesRefRe(QStringLiteral(R"(/Pages\s+(\d+)\s+0\s+R)"));
    const auto pagesMatch = pagesRefRe.match(rootSlice);
    if (!pagesMatch.hasMatch())
        return true;
    const int pagesRootId = pagesMatch.captured(1).toInt();

    QVector<int> pageObjs;
    collectPageObjectIds(file, objOffsets, pagesRootId, pageObjs);
    if (pageObjs.isEmpty())
        return true;

    // 5. Agrupar links válidos por página origen
    QHash<int, QVector<PdfExportLink>> bySrcPage;
    for (const auto& lnk : links) {
        if (lnk.srcPage >= 0 && lnk.srcPage < pageObjs.size()
            && lnk.dstPage >= 0 && lnk.dstPage < pageObjs.size()
            && lnk.srcPage != lnk.dstPage) {
            bySrcPage[lnk.srcPage].append(lnk);
        }
    }
    if (bySrcPage.isEmpty())
        return true;

    // Comprobar si el archivo termina en '\n' leyendo solo el último byte
    bool endsWithNewline = true;
    if (file.seek(fileSize - 1)) {
        char lastCh = '\n';
        if (file.read(&lastCh, 1) == 1)
            endsWithNewline = (lastCh == '\n');
    }

    QByteArray delta;
    if (!endsWithNewline)
        delta.append('\n');
    const qint64 baseOffset = fileSize;

    struct XrefEntry {
        int objId = 0;
        qint64 offset = 0;
    };
    QVector<XrefEntry> xrefEntries;

    for (auto it = bySrcPage.cbegin(); it != bySrcPage.cend(); ++it) {
        const int srcIdx = it.key();
        const int pageObjId = pageObjs.at(srcIdx);
        if (!objOffsets.contains(pageObjId))
            continue;

        // Leer solo los ~300 bytes de este objeto /Page
        const QString pageObjStr = QString::fromLatin1(readPdfObjectAt(file, objOffsets.value(pageObjId), 16384));
        const qsizetype openDict = pageObjStr.indexOf(QStringLiteral("<<"));
        const qsizetype closeDict = pageObjStr.lastIndexOf(QStringLiteral(">>"));
        if (openDict < 0 || closeDict <= openDict + 2)
            continue;
        QString dictBody = pageObjStr.mid(openDict + 2, closeDict - openDict - 2);

        QStringList annotRefs;
        for (const auto& lnk : it.value()) {
            const int annotId = nextObjId++;
            const int dstObjId = pageObjs.at(lnk.dstPage);
            xrefEntries.append({annotId, baseOffset + delta.size()});
            const QByteArray annotObj =
                QStringLiteral("%1 0 obj\n<< /Type /Annot /Subtype /Link /F 4 /H /I "
                               "/Rect [%2 %3 %4 %5] /Border [0 0 0] "
                               "/A << /S /GoTo /D [%6 0 R /XYZ 0 10000 0] >> >>\nendobj\n")
                    .arg(annotId)
                    .arg(lnk.rectPt.left(), 0, 'f', 2)
                    .arg(lnk.rectPt.top(), 0, 'f', 2)
                    .arg(lnk.rectPt.right(), 0, 'f', 2)
                    .arg(lnk.rectPt.bottom(), 0, 'f', 2)
                    .arg(dstObjId)
                    .toLatin1();
            delta.append(annotObj);
            annotRefs.append(QStringLiteral("%1 0 R").arg(annotId));
        }

        if (annotRefs.isEmpty())
            continue;
        const QString annotsJoined = annotRefs.join(QLatin1Char(' '));
        static const QRegularExpression existingAnnotsRe(QStringLiteral(R"(/Annots\s*\[([^\]]*)\])"));
        if (existingAnnotsRe.match(dictBody).hasMatch()) {
            dictBody.replace(existingAnnotsRe, QStringLiteral("/Annots [\\1 %1]").arg(annotsJoined));
        } else {
            dictBody.append(QStringLiteral("\n/Annots [%1]\n").arg(annotsJoined));
        }

        xrefEntries.append({pageObjId, baseOffset + delta.size()});
        delta.append(QStringLiteral("%1 0 obj\n<<%2>>\nendobj\n")
                         .arg(pageObjId)
                         .arg(dictBody)
                         .toLatin1());
    }

    file.close();
    if (xrefEntries.isEmpty())
        return true;

    std::sort(xrefEntries.begin(), xrefEntries.end(),
              [](const XrefEntry& a, const XrefEntry& b) { return a.objId < b.objId; });

    const qint64 newXrefOffset = baseOffset + delta.size();
    delta.append("xref\n");
    for (const auto& e : xrefEntries) {
        delta.append(QStringLiteral("%1 1\n%2 00000 n \n")
                         .arg(e.objId)
                         .arg(e.offset, 10, 10, QLatin1Char('0'))
                         .toLatin1());
    }
    delta.append(QStringLiteral("trailer\n<< /Size %1 /Root %2 0 R /Prev %3 >>\nstartxref\n%4\n%%EOF\n")
                     .arg(nextObjId)
                     .arg(rootObjId)
                     .arg(prevXref)
                     .arg(newXrefOffset)
                     .toLatin1());

    if (!file.open(QIODevice::WriteOnly | QIODevice::Append))
        return false;
    const bool ok = (file.write(delta) == delta.size());
    file.close();
    return ok;
}

bool isValidRect(const QRectF& rect) {
    return !rect.isEmpty()
        && isFinite(rect.left())
        && isFinite(rect.top())
        && isFinite(rect.width())
        && isFinite(rect.height())
        && rect.width() > 0.0
        && rect.height() > 0.0;
}

QRectF strokeBounds(const Stroke& s) {
    QVector<StrokePoint> validPoints;
    validPoints.reserve(s.points.size());
    for (const auto& pt : s.points) {
        if (isFinite(pt.x) && isFinite(pt.y))
            validPoints.append(pt);
    }
    if (validPoints.isEmpty())
        return {};

    auto controls = validPoints;
    // Catmull-Rom segments live inside their cubic control hull, including
    // overshoot outside the input-point rectangle on sharp handwriting turns.
    for (qsizetype i = 0; i + 1 < validPoints.size(); ++i) {
        const auto& a = validPoints[std::max<qsizetype>(0, i - 1)];
        const auto& b = validPoints[i];
        const auto& c = validPoints[i + 1];
        const auto& d = validPoints[std::min(i + 2, validPoints.size() - 1)];
        controls.append({b.x + (c.x - a.x) / 6.0, b.y + (c.y - a.y) / 6.0});
        controls.append({c.x - (d.x - b.x) / 6.0, c.y - (d.y - b.y) / 6.0});
    }
    const double strokeSize = (isFinite(s.size) && s.size > 0.0) ? s.size : 0.0;
    const double margin = std::max(strokeSize * 1.4, 4.0);
    QRectF bounds = computeBounds(controls, margin);
    if (s.linePattern == LinePattern::Arrow || s.linePattern == LinePattern::DoubleArrow) {
        ShapeItem arrows;
        arrows.kind = ShapeKind::Polyline;
        arrows.size = strokeSize;
        arrows.linePattern = s.linePattern;
        for (const auto& point : validPoints)
            arrows.vertices.append({point.x, point.y});
        const QRectF arrowBounds = computeShapeBounds(arrows);
        if (isValidRect(arrowBounds))
            bounds = bounds.united(arrowBounds);
    }
    return bounds;
}

QVector<QRectF> pdfPageBounds(const PageData& document, PageFormat pageFormat) {
    const auto& images = document.images;
    QVector<QRectF> pages;
    QVector<const ImageItem*> pdfPages;
    for (const auto& image : images) {
        if (image.isPdfPage && isValidRect(image.rect))
            pdfPages.append(&image);
    }
    if (pdfPages.isEmpty()) {
        if (isValidRect(document.notesSheetRect)) {
            pages.append(document.notesSheetRect);
            return pages;
        }
        QRectF bounds;
        bool first = true;
        auto add = [&](const QRectF& r) {
            if (!isValidRect(r))
                return;
            if (first) {
                bounds = r;
                first = false;
            } else {
                bounds = bounds.united(r);
            }
        };
        for (const auto& layer : pageSlices(document)) { // lo oculto no agranda la hoja
            for (const auto& s : layer.strokes)
                if (!s.points.isEmpty())
                    add(strokeBounds(s));
            for (const auto& s : layer.shapes)
                add(computeShapeBounds(s));
            for (const auto& image : layer.images)
                add(image.rect);
            for (const auto& item : layer.texts)
                add(textBounds(item));
        }

        const auto sheet = sheetRectForPageFormat(pageFormat);
        if (isValidRect(sheet)) {
            QRectF extent = sheet;
            if (!first && !sheet.contains(bounds))
                extent = extent.united(bounds.adjusted(-20.0, -20.0, 20.0, 20.0));
            pages.append(extent);
        } else {
            if (first)
                bounds = QRectF(0.0, 0.0, 1000.0, 700.0);
            pages.append(bounds.adjusted(-40.0, -40.0, 40.0, 40.0));
        }
    } else {
        for (const auto* page : pdfPages)
            pages.append(page->rect);
        // Each annotation belongs to its closest slide. Include marginal notes
        // without exploding every slide to the complete infinite-board extent.
        auto assign = [&](const QRectF& bounds) {
            if (!isValidRect(bounds))
                return;
            qsizetype best = 0;
            double distance = std::numeric_limits<double>::max();
            const QPointF p = bounds.center();
            for (qsizetype i = 0; i < pdfPages.size(); ++i) {
                const QRectF rect = pdfPages[i]->rect;
                const double dx = std::max({rect.left() - p.x(), 0.0, p.x() - rect.right()});
                const double dy = std::max({rect.top() - p.y(), 0.0, p.y() - rect.bottom()});
                const double d = dx * dx + dy * dy;
                if (isFinite(d) && d < distance) {
                    distance = d;
                    best = i;
                }
            }
            pages[best] = pages[best].united(bounds);
        };
        for (const auto& layer : pageSlices(document)) {
            for (const auto& s : layer.strokes)
                if (!s.points.isEmpty())
                    assign(strokeBounds(s));
            for (const auto& s : layer.shapes)
                assign(computeShapeBounds(s));
            for (const auto& image : layer.images)
                assign(image.rect);
            for (const auto& item : layer.texts)
                assign(textBounds(item));
        }
        for (auto& rect : pages)
            rect.adjust(-20.0, -20.0, 20.0, 20.0);
    }
    return pages;
}

} // namespace

bool exportDocumentToPdf(const QString& path, const QVector<Stroke>& strokes,
                         const QVector<ShapeItem>& shapes, const QVector<ImageItem>& images,
                         const ThemeConfig& theme, BackgroundTemplate tpl,
                         const QVector<TextItem>& texts) {
    PageData p;
    p.strokes = strokes;
    p.shapes = shapes;
    p.images = images;
    p.texts = texts;
    return exportPagesToPdf(path, {p}, theme, tpl);
}

bool exportPagesToPdf(const QString& path, const QVector<PageData>& notebook,
                      const ThemeConfig& theme, BackgroundTemplate tpl, PageFormat pageFormat,
                      double templateScale) {
    // Keep the logical page attached to every PDF sheet: equal world coordinates
    // on different notebook pages must never merge their annotations.
    const QVector<PageData> documents = notebook.isEmpty() ? QVector<PageData>{PageData{}} : notebook;
    struct Sheet {
        qsizetype document;
        QRectF rect;
    };
    QVector<Sheet> pages;
    for (qsizetype i = 0; i < documents.size(); ++i) {
        for (const auto& rect : pdfPageBounds(documents[i], pageFormat)) {
            if (isValidRect(rect))
                pages.append({i, rect});
        }
    }
    if (pages.isEmpty())
        return false;

    QVector<PdfExportLink> exportLinks;
    QHash<QString, int> pageIndexById;
    QHash<QString, int> pageIndexByPdfKey;
    for (qsizetype pIdx = 0; pIdx < pages.size(); ++pIdx) {
        const auto& doc = documents[pages[pIdx].document];
        if (!doc.id.isEmpty() && !pageIndexById.contains(doc.id))
            pageIndexById.insert(doc.id, int(pIdx));
        for (const auto& img : doc.images) {
            if (img.isPdfPage && img.pdfPageIndex >= 0 && !img.pdfSourcePath.isEmpty()) {
                const QString k = img.pdfSourcePath + QLatin1Char('|') + QString::number(img.pdfPageIndex);
                if (!pageIndexByPdfKey.contains(k))
                    pageIndexByPdfKey.insert(k, int(pIdx));
            }
        }
    }

    if (path.isEmpty() || pages.isEmpty())
        return false;
    PdfPageCache::instance().evictPath(path);

    QTemporaryFile tempPdf(path + QStringLiteral(".XXXXXX.tmp"));
    if (!tempPdf.open())
        return false;
    const QString tempPath = tempPdf.fileName();
    bool success = true;
    {
        QPdfWriter writer(&tempPdf);
        writer.setResolution(144);
        writer.setTitle(QStringLiteral("Finily"));
        writer.setCreator(QStringLiteral("Finily"));
        double lastPageWidthPt = 0.0;
        double lastPageHeightPt = 0.0;
        auto layout = [&](const QRectF& rect) {
            if (!isValidRect(rect))
                return false;
            const double maxDim = std::max(rect.width(), rect.height());
            if (!isFinite(maxDim) || maxDim <= 0.0)
                return false;
            // One world pixel is 0.75pt; coordinates remain vector paths.
            const double scale = std::min(25.4 / 96.0, 4800.0 / maxDim);
            const QSizeF millimeters = rect.size() * scale;
            if (!isFinite(millimeters.width()) || !isFinite(millimeters.height())
                || millimeters.width() <= 0.0 || millimeters.height() <= 0.0) {
                return false;
            }
            lastPageWidthPt = millimeters.width() * (72.0 / 25.4);
            lastPageHeightPt = millimeters.height() * (72.0 / 25.4);
            return writer.setPageLayout(QPageLayout(
                QPageSize(millimeters, QPageSize::Millimeter, QString(), QPageSize::ExactMatch),
                QPageLayout::Portrait, QMarginsF(), QPageLayout::Millimeter));
        };
        if (!layout(pages.front().rect))
            return false;
        const Watermark mark = watermark(WatermarkPlace::Export);
        QPainter painter;
        if (!painter.begin(&writer))
            return false;
        for (qsizetype page = 0; page < pages.size(); ++page) {
            const auto rect = pages[page].rect;
            const auto& document = documents[pages[page].document];
            const auto& images = document.images;
            const auto pageTemplate = document.background.value_or(tpl);
            if (page > 0) {
                if (!layout(rect) || !writer.newPage()) {
                    success = false;
                    break;
                }
            }
            const double sx = double(writer.width()) / rect.width();
            const double sy = double(writer.height()) / rect.height();
            if (!isFinite(sx) || !isFinite(sy) || sx <= 0.0 || sy <= 0.0) {
                success = false;
                break;
            }
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.scale(sx, sy);
            painter.translate(-rect.left(), -rect.top());
            painter.setClipRect(rect);

            const bool imported = std::any_of(images.cbegin(), images.cend(), [](const ImageItem& image) {
                return image.isPdfPage && isValidRect(image.rect);
            });
            const bool hasBackdrop = document.backdrop && document.backdrop->isValid();
            const ThemeConfig pageTheme = hasBackdrop ? effectiveThemeConfig(theme.id, document.backdrop->solidColor) : theme;
            const bool lightHlBg = !pageTheme.isDark || imported;
            const auto sheet = imported ? QRectF()
                : (isValidRect(document.notesSheetRect) ? document.notesSheetRect
                                                        : sheetRectForPageFormat(pageFormat));
            const double tplScale = clampTemplateScale(templateScale);
            if (sheet.isEmpty()) {
                painter.fillRect(rect, theme.background);
                if (hasBackdrop)
                    drawPageBackdrop(painter, rect, *document.backdrop);
                drawBackgroundTemplate(painter, pageTemplate, pageTheme, Viewport{}, rect, tplScale);
            } else {
                painter.fillRect(rect, theme.isDark ? QColor("#0c0e13") : QColor("#e6e7ec"));
                painter.save();
                painter.setClipRect(sheet, Qt::IntersectClip);
                painter.fillRect(sheet, theme.background);
                if (hasBackdrop)
                    drawPageBackdrop(painter, sheet, *document.backdrop);
                drawBackgroundTemplate(painter, pageTemplate, pageTheme, Viewport{}, sheet, tplScale, sheet);
                painter.restore();
            }
            const auto drawImages = [&](const QVector<ImageItem>& from, bool pdf) {
                for (const auto& image : from) {
                    const bool canRenderPdf = image.isPdfPage && image.pdfPageIndex >= 0
                        && !image.pdfSourcePath.isEmpty() && image.rect.width() > 0.0
                        && image.rect.height() > 0.0;
                    if (image.isPdfPage == pdf && image.rect.intersects(rect)
                        && (!image.image.isNull() || canRenderPdf)) {
                        QImage pixels = image.image;
                        if (canRenderPdf) {
                            // Resolución adaptativa según cantidad de páginas para mantener nitidez
                            // sin disparar la RAM ni el tamaño del PDF en libros de 50-200 páginas.
                            const double maxExportDim = (pages.size() > 50) ? 1500.0
                                                      : (pages.size() > 20) ? 1800.0
                                                                            : 2200.0;
                            const double k = maxExportDim / std::max(image.rect.width(), image.rect.height());
                            const QImage hi = PdfPageCache::renderSync(
                                image.pdfSourcePath, image.pdfPageIndex,
                                QSize(std::max(1, int(image.rect.width() * k)),
                                      std::max(1, int(image.rect.height() * k))));
                            if (!hi.isNull())
                                pixels = hi;
                            // Conservar también los enlaces internos originales del PDF (p. ej. índice de Canva).
                            if (lastPageWidthPt > 0.0 && lastPageHeightPt > 0.0) {
                                const auto origLinks =
                                    PdfPageCache::linksForPage(image.pdfSourcePath, image.pdfPageIndex);
                                for (const auto& ol : origLinks) {
                                    if (ol.targetPage < 0)
                                        continue;
                                    const QString dstKey = image.pdfSourcePath + QLatin1Char('|')
                                                         + QString::number(ol.targetPage);
                                    const int dstIdx = pageIndexByPdfKey.value(dstKey, -1);
                                    if (dstIdx < 0 || dstIdx == int(page))
                                        continue;
                                    const QRectF worldR(
                                        image.rect.left() + ol.rectNorm.left() * image.rect.width(),
                                        image.rect.top() + ol.rectNorm.top() * image.rect.height(),
                                        ol.rectNorm.width() * image.rect.width(),
                                        ol.rectNorm.height() * image.rect.height());
                                    const double x1 = (worldR.left() - rect.left()) / rect.width() * lastPageWidthPt;
                                    const double x2 = (worldR.right() - rect.left()) / rect.width() * lastPageWidthPt;
                                    const double yTop = (worldR.top() - rect.top()) / rect.height() * lastPageHeightPt;
                                    const double yBot = (worldR.bottom() - rect.top()) / rect.height() * lastPageHeightPt;
                                    const QRectF pdfR(std::min(x1, x2),
                                                      lastPageHeightPt - std::max(yTop, yBot),
                                                      std::abs(x2 - x1),
                                                      std::abs(yBot - yTop));
                                    if (pdfR.width() > 1.0 && pdfR.height() > 1.0)
                                        exportLinks.append({int(page), pdfR, dstIdx});
                                }
                            }
                        }
                        if (pixels.isNull())
                            continue;
                        drawImageItem(painter, image, pixels);
                    }
                }
            };
            drawImages(images, true);
            for (const LayerSlice& layer : pageSlices(document)) {
                painter.save();
                painter.setOpacity(painter.opacity() * layer.opacity);
                drawImages(layer.images, false);
                for (const auto& s : layer.shapes) {
                    if (s.kind == ShapeKind::ShadedRegion && computeShapeBounds(s).intersects(rect))
                        drawShape(painter, s);
                }
                for (const auto& s : layer.strokes) {
                    if (s.tool == ToolType::Highlighter && strokeBounds(s).intersects(rect))
                        drawStroke(painter, s, lightHlBg);
                }
                for (const auto& s : layer.shapes) {
                    if (s.kind != ShapeKind::ShadedRegion && computeShapeBounds(s).intersects(rect))
                        drawShape(painter, s);
                }
                for (const auto& s : layer.strokes) {
                    if (s.tool != ToolType::Highlighter && strokeBounds(s).intersects(rect))
                        drawStroke(painter, s, lightHlBg);
                }
                painter.setRenderHint(QPainter::TextAntialiasing);
                for (const auto& item : layer.texts) {
                    if (textBounds(item).intersects(rect))
                        drawRichTextItem(painter, item, pageTheme.isDark);
                }
                painter.restore();
            }
            for (const auto& anchor : document.noteAnchors) {
                const QRectF badge = noteAnchorBadgeRect(anchor);
                if (anchor.rect.intersects(rect) || badge.intersects(rect)) {
                    drawNoteAnchor(painter, anchor, false);
                    const int dstPage = pageIndexById.value(anchor.targetPageId, -1);
                    if (dstPage >= 0 && dstPage != int(page)
                        && lastPageWidthPt > 0.0 && lastPageHeightPt > 0.0) {
                        const QRectF hitWorld = anchor.isReturn ? anchor.rect : badge.united(anchor.rect);
                        const double x1 = (hitWorld.left() - rect.left()) / rect.width() * lastPageWidthPt;
                        const double x2 = (hitWorld.right() - rect.left()) / rect.width() * lastPageWidthPt;
                        // En PDF el origen Y está en la esquina inferior izquierda.
                        const double yTop = (hitWorld.top() - rect.top()) / rect.height() * lastPageHeightPt;
                        const double yBot = (hitWorld.bottom() - rect.top()) / rect.height() * lastPageHeightPt;
                        const QRectF pdfRect(std::min(x1, x2),
                                             lastPageHeightPt - std::max(yTop, yBot),
                                             std::abs(x2 - x1),
                                             std::abs(yBot - yTop));
                        if (pdfRect.width() > 1.0 && pdfRect.height() > 1.0)
                            exportLinks.append({int(page), pdfRect, dstPage});
                    }
                }
            }
            drawWatermark(painter, sheet.isEmpty() ? rect : sheet, !lightHlBg, mark);
            painter.restore();
        }
        if (!painter.end())
            success = false;
    }
    if (!success)
        return false;
    if (!tempPdf.flush())
        return false;
    tempPdf.close();

    if (!exportLinks.isEmpty() && !injectPdfInternalLinks(tempPath, exportLinks))
        return false;

    QFile srcFile(tempPath);
    if (!srcFile.open(QIODevice::ReadOnly))
        return false;
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly))
        return false;
    while (!srcFile.atEnd()) {
        const QByteArray chunk = srcFile.read(64 * 1024);
        if (chunk.isEmpty() && srcFile.error() != QFile::NoError) {
            output.cancelWriting();
            return false;
        }
        if (output.write(chunk) != chunk.size()) {
            output.cancelWriting();
            return false;
        }
    }
    srcFile.close();
    if (!output.commit())
        return false;
    PdfPageCache::instance().evictPath(path);
    return true;
}

} // namespace finily
