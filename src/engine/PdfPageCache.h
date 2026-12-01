#pragma once

#include "core/Types.h"

#include <QImage>
#include <QObject>
#include <QRect>
#include <QSize>
#include <QString>

class QPainter;

namespace finily {

// Render bajo demanda de páginas PDF a la resolución exacta de pantalla.
// Al importar, cada página guarda solo una vista previa liviana (`ImageItem::image`).
// Al dibujar, se pide en un hilo aparte la zona visible a la escala exacta del zoom
// y se pega 1:1 sobre los píxeles del dispositivo, como hace un visor de PDF.
class PdfPageCache : public QObject {
    Q_OBJECT
public:
    static PdfPageCache& instance();

    struct Tile {
        QImage image;
        QRect clip;   // zona que cubre, en píxeles de la página escalada a `scaled`
        QSize scaled; // tamaño total de la página con el que se renderizó
    };

    // Devuelve el último tile listo para esa página (puede ser nulo o de otra escala)
    // y encola uno nuevo si no cubre `visibleClip` a la escala `scaled` exacta.
    Tile requestTile(const QString& path, int page, QSize scaled, QRect visibleClip);

    // Render síncrono y sin caché (exportación). Nula si falla.
    static QImage renderSync(const QString& path, int page, QSize size);

signals:
    void pageRendered(const QString& path, int page);

private:
    PdfPageCache();
    ~PdfPageCache() override;
    struct Impl;
    Impl* d;
};

// Dibuja una página PDF del lienzo. `p` debe estar en coordenadas de mundo
// (translate(vp.x, vp.y) + scale(vp.zoom)) sobre un dispositivo de `dpr` dado.
// Pinta la vista previa y encima, si está listo, el tile nítido sin remuestreo.
void drawPdfPage(QPainter& p, const ImageItem& page, const Viewport& vp, double dpr,
                 const QRectF& visibleWorld);

} // namespace finily
