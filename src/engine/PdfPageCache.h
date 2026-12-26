#pragma once

#include "core/Types.h"

#include <QImage>
#include <QObject>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QUrl>
#include <QVector>

class QPainter;

namespace finily {

struct PdfLinkItem {
    QRectF rectNorm; // Coordenadas normalizadas [0..1] sobre la página PDF
    int targetPage = -1;
    QPointF targetLocationNorm; // Posición normalizada opcional dentro de la página destino
    QUrl url;
};

struct PdfBookmarkItem {
    QString title;
    int page = -1;
    int level = 0;
};

// Render bajo demanda de páginas PDF a la resolución exacta de pantalla.
// Al importar, cada página guarda solo una vista previa liviana (`ImageItem::image`).
// Al dibujar, se pide en un hilo aparte la zona visible a la escala exacta del zoom
// y se pega 1:1 sobre los píxeles del dispositivo, como hace un visor de PDF.
class PdfPageCache : public QObject {
    Q_OBJECT
public:
    static PdfPageCache& instance();

    // Topes de la caché: la mitad en equipos con 4 GB o menos. La página que se está viendo se
    // conserva siempre a su resolución exacta, aunque ella sola pase del tope.
    struct Limits {
        qint64 bytes = 0;
        int thumbs = 0;
    };
    static Limits limitsFor(qint64 totalMemoryBytes);

    struct Tile {
        QImage image;
        QRect clip;   // zona que cubre, en píxeles de la página escalada a `scaled`
        QSize scaled; // tamaño total de la página con el que se renderizó
    };

    // Devuelve el último tile listo para esa página (puede ser nulo o de otra escala)
    // y encola uno nuevo si no cubre `visibleClip` a la escala `scaled` exacta.
    Tile requestTile(const QString& path, int page, QSize scaled, QRect visibleClip);

    // Devuelve una vista general de página completa ya renderizada (hasta ~1600 px) si existe,
    // para evitar huecos o bordes bruscos al alejar el zoom tras una vista recortada en alta resolución.
    QImage cachedOverview(const QString& path, int page) const;

    // Devuelve una miniatura cacheada si ya existe; si no, la encola en segundo plano
    // (sin bloquear la UI) y emite `thumbnailRendered(path, page)` al terminar.
    QImage requestThumbnail(const QString& path, int page, QSize size);

    // Render síncrono y sin caché (exportación). Nula si falla.
    static QImage renderSync(const QString& path, int page, QSize size);

    // Render síncrono de un recorte normalizado [0..1] en alta nitidez (para apuntes y copiar recorte).
    static QImage renderCropSync(const QString& path, int page, const QRectF& normRect,
                                 int targetCropMaxPx = 1400);

    // Enlaces internos/externos de una página PDF (cacheados en memoria, O(1) en hover).
    static QVector<PdfLinkItem> linksForPage(const QString& path, int page);

    // Índice / marcadores embebidos del PDF (o extraídos de los links de índice si no hay Outlines).
    static QVector<PdfBookmarkItem> bookmarksFor(const QString& path);

    // Rectángulos normalizados [0..1] por línea del texto PDF seleccionado entre dos puntos.
    static QVector<QRectF> textSelectionRects(const QString& path, int page,
                                              const QPointF& startNorm, const QPointF& endNorm);

    // Cierra handles abiertos y descarta entradas cacheadas para `path` (permite sobrescribir/borrar en Windows).
    void evictPath(const QString& path);
    // Cierra hilos y documentos abiertos antes de destruir QCoreApplication.
    void shutdown();

signals:
    void pageRendered(const QString& path, int page);
    void thumbnailRendered(const QString& path, int page);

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
