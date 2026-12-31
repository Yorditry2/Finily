#include "ui/editor/EditorPageThumbs.h"

#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/PdfPageCache.h"
#include "ui/CanvasWidget.h"

#include <QFileInfo>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace finily {

PageLook pageLookOf(const CanvasWidget& canvas) {
    return {canvas.themeId(), canvas.customBackground(), canvas.defaultBackgroundTemplate(),
            canvas.pageFormat(), canvas.templateScale()};
}

bool isEndlessPage(const CanvasWidget& canvas, int page) {
    const PageData* data = canvas.pageDataAt(page);
    return data && !canvas.pdfPageRef(page).valid() && data->notesSheetRect.isEmpty()
        && canvas.pageFormat() == PageFormat::Infinite && !canvas.isPresentationDocument();
}

double pageAspect(const CanvasWidget& canvas, int page) {
    const double ar = isEndlessPage(canvas, page) ? 1.4 : canvas.pdfPageRef(page).aspectRatio;
    return std::clamp(ar > 0.1 ? ar : 0.78, 0.45, 2.4);
}

QByteArray pageContentKey(const PageData& page) {
    size_t h = qHash(page.background ? int(*page.background) + 1 : 0);
    if (page.backdrop)
        h = qHashMulti(h, page.backdrop->solidColor.rgba());
    h = qHashMulti(h, page.strokes.size(), page.shapes.size(), page.texts.size(), page.images.size());
    const auto mixEnds = [&h](const auto& items) {
        if (!items.isEmpty())
            h = qHashMulti(h, items.constFirst().id, items.constLast().id);
    };
    mixEnds(page.strokes);
    mixEnds(page.shapes);
    mixEnds(page.texts);
    for (const ImageItem& image : page.images)
        h = qHashMulti(h, image.id, image.pdfSourcePath, image.pdfPageIndex);
    return QByteArray::number(qulonglong(h), 36);
}

PageData detachedPage(const PageData& page) {
    PageData copy = page;
    copy.strokes.detach();
    for (Stroke& s : copy.strokes) {
        s.cachedPath = QPainterPath{};
        s.cachedShapeHash = 0;
    }
    copy.shapes.detach();
    return copy;
}

QImage renderPageImage(PageData page, const PageLook& look, const QSize& px) {
    if (px.isEmpty())
        return {};
    for (ImageItem& image : page.images) {
        if (!image.isPdfPage || image.pdfPageIndex < 0 || !QFileInfo::exists(image.pdfSourcePath))
            continue;
        const QImage sharp = PdfPageCache::renderSync(image.pdfSourcePath, image.pdfPageIndex, px);
        if (!sharp.isNull())
            image.image = sharp;
    }
    // renderPageThumbnail trabaja al doble, deja 4 px de aire por lado y, sin tamaño de papel, otros 28
    // alrededor de la hoja del PDF: se pide de más y se recorta justo la hoja.
    QRectF sheet = page.notesSheetRect;
    for (const ImageItem& image : std::as_const(page.images)) {
        if (image.isPdfPage && !image.rect.isEmpty()) {
            sheet = image.rect;
            break;
        }
    }
    // Las imágenes grandes se reducen antes con suavizado: si no, los recortes salen con dientes.
    const QRectF paper = sheet.isEmpty() ? sheetRectForPageFormat(look.format) : sheet;
    if (!paper.isEmpty()) {
        const double scale = px.width() / paper.width();
        for (ImageItem& image : page.images) {
            const QSize fit = (image.rect.size() * scale).toSize();
            if (!image.isPdfPage && !fit.isEmpty() && image.image.width() > fit.width() * 3 / 2)
                image.image = image.image.scaled(fit, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
    }
    const bool padded = !sheet.isEmpty() && sheetRectForPageFormat(look.format).isEmpty();
    const double zoom = padded ? px.width() * 0.5 / sheet.width() : 0.0;
    const QSize half(int(std::ceil(px.width() * 0.5 + 56.0 * zoom)) + 8,
                     int(std::ceil(px.height() * 0.5 + 56.0 * zoom)) + 8);
    const QPoint corner(half.width() - px.width() / 2, half.height() - px.height() / 2);
    QImage out = renderPageThumbnail(page, look.theme, look.tpl, look.format, half, look.templateScale,
                                     look.customBackground)
                     .copy(QRect(corner, px));
    out.setDevicePixelRatio(1.0);
    return out;
}

PageThumbs::PageThumbs(QObject* parent)
    : QObject(parent),
      m_cache(24 * 1024) {
    m_pool.setMaxThreadCount(2);
}

PageThumbs::~PageThumbs() {
    m_pool.clear();
    m_pool.waitForDone();
}

void PageThumbs::clear() {
    ++m_epoch;
    m_cache.clear();
    m_running.clear();
}

void PageThumbs::render(const QByteArray& key, const PageData& page, const PageLook& look, const QSize& px,
                        qreal radius) {
    if (px.isEmpty() || m_running.contains(key))
        return;
    m_running.insert(key);
    m_pool.start([this, key, data = detachedPage(page), look, px, radius, epoch = m_epoch]() mutable {
        const QImage flat = renderPageImage(std::move(data), look, px);
        QImage out(px, QImage::Format_ARGB32_Premultiplied);
        out.fill(Qt::transparent);
        QPainter p(&out);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(QBrush(flat.isNull() ? QImage() : flat));
        p.drawRoundedRect(QRectF(QPointF(0, 0), QSizeF(px)), radius, radius);
        p.end();
        // El destructor espera a los hilos: `this` sigue vivo aquí.
        QMetaObject::invokeMethod(this, [this, key, out, epoch] {
            if (epoch != m_epoch)
                return;
            m_running.remove(key);
            m_cache.insert(key, new QPixmap(QPixmap::fromImage(out)), std::max(1, int(out.sizeInBytes() / 1024)));
            emit ready();
        }, Qt::QueuedConnection);
    });
}

} // namespace finily
