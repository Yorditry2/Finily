#include "PdfImport.h"

#include "core/Utils.h"

#include <QFileInfo>
#include <QPdfDocument>

#include <algorithm>
#include <cmath>

namespace finily {

QVector<ImageItem> importPdfPages(const QString& path, double startY) {
    QVector<ImageItem> pages;
    if (!isFinite(startY))
        return pages;
    QPdfDocument document;
    if (document.load(path) != QPdfDocument::Error::None)
        return pages;
    const int total = document.pageCount();
    const QString absPath = QFileInfo(path).absoluteFilePath();
    // Solo rasterizamos una vista previa liviana de las primeras páginas (portada y vista inicial);
    // el resto queda diferido y PdfPageCache renderiza cada página nítida a demanda al 1:1.
    constexpr int kEagerPreviewPages = 4;
    pages.reserve(total);
    for (int i = 0; i < total; ++i) {
        const QSizeF points = document.pagePointSize(i);
        if (points.width() <= 0 || points.height() <= 0
            || !isFinite(points.width()) || !isFinite(points.height())) {
            continue;
        }
        const double worldScale = 1000.0 / points.width();
        const QSizeF world = points * worldScale;
        QImage image;
        if (i < kEagerPreviewPages) {
            const double rasterScale = std::min(
                0.75 * worldScale,
                700.0 / std::max(points.width(), points.height()));
            if (isFinite(rasterScale) && rasterScale > 0.0) {
                const QSize raster(std::max(1, int(std::ceil(points.width() * rasterScale))),
                                   std::max(1, int(std::ceil(points.height() * rasterScale))));
                QImage rendered = document.render(i, raster);
                if (!rendered.isNull()) {
                    // Componer sobre fondo blanco opaco para que PDFs con transparencia no se vean oscuros en DarkBoard.
                    image = QImage(rendered.size(), QImage::Format_ARGB32_Premultiplied);
                    image.fill(Qt::white);
                    QPainter bg(&image);
                    bg.drawImage(0, 0, rendered);
                }
            }
        }
        ImageItem page;
        page.id = freshId();
        // Cada hoja del PDF vive centrada en su propia página del cuaderno (estilo PPT/GoodNotes).
        page.rect = QRectF(-world.width() / 2.0, -world.height() / 2.0, world.width(), world.height());
        page.image = image;
        page.isPdfPage = true;
        page.pdfPageIndex = i;
        page.pdfSourcePath = absPath;
        pages.append(page);
    }
    return pages;
}

} // namespace finily
