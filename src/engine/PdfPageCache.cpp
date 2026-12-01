#include "PdfPageCache.h"

#include <QCoreApplication>
#include <QHash>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>

#include <cmath>

#ifndef Q_OS_ANDROID
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#endif

namespace finily {

void drawPdfPage(QPainter& p, const ImageItem& page, const Viewport& vp, double dpr,
                 const QRectF& visibleWorld) {
    if (!page.image.isNull())
        p.drawImage(page.rect, page.image);
    if (page.pdfPageIndex < 0 || page.pdfSourcePath.isEmpty() || page.rect.width() <= 0.0
        || page.rect.height() <= 0.0 || vp.zoom <= 0.0 || dpr <= 0.0)
        return;

    // Tamaño de la página completa en píxeles de dispositivo al zoom actual.
    const double k = vp.zoom * dpr;
    const QSize scaled(std::max(1, int(std::lround(page.rect.width() * k))),
                       std::max(1, int(std::lround(page.rect.height() * k))));
    const QRectF vis = visibleWorld.intersected(page.rect);
    if (vis.isEmpty())
        return;
    const double sx = scaled.width() / page.rect.width();
    const double sy = scaled.height() / page.rect.height();
    const QRect clip = QRectF((vis.left() - page.rect.left()) * sx, (vis.top() - page.rect.top()) * sy,
                              vis.width() * sx, vis.height() * sy)
                           .toAlignedRect()
                           .intersected(QRect(QPoint(0, 0), scaled));
    const PdfPageCache::Tile tile =
        PdfPageCache::instance().requestTile(page.pdfSourcePath, page.pdfPageIndex, scaled, clip);
    if (tile.image.isNull() || tile.scaled.isEmpty())
        return;

    // Dónde cae el píxel (0,0) del tile, en coordenadas de mundo.
    const double tx = page.rect.left() + tile.clip.x() * page.rect.width() / tile.scaled.width();
    const double ty = page.rect.top() + tile.clip.y() * page.rect.height() / tile.scaled.height();
    if (tile.scaled == scaled) {
        // Escala exacta: blit 1:1 alineado a la grilla de píxeles. Sin remuestreo = nítido.
        const double devX = std::round((vp.x + tx * vp.zoom) * dpr);
        const double devY = std::round((vp.y + ty * vp.zoom) * dpr);
        QImage img = tile.image;
        img.setDevicePixelRatio(dpr);
        p.save();
        p.resetTransform();
        p.setRenderHint(QPainter::SmoothPixmapTransform, false);
        p.drawImage(QPointF(devX / dpr, devY / dpr), img);
        p.restore();
    } else {
        // Tile de otra escala (justo tras un zoom): provisional, reescalado, hasta que llegue el exacto.
        p.drawImage(QRectF(tx, ty, tile.clip.width() * page.rect.width() / tile.scaled.width(),
                           tile.clip.height() * page.rect.height() / tile.scaled.height()),
                    tile.image);
    }
}

#ifdef Q_OS_ANDROID

struct PdfPageCache::Impl {};
PdfPageCache::PdfPageCache() : d(new Impl) {}
PdfPageCache::~PdfPageCache() { delete d; }
PdfPageCache& PdfPageCache::instance() {
    static PdfPageCache cache;
    return cache;
}
PdfPageCache::Tile PdfPageCache::requestTile(const QString&, int, QSize, QRect) { return {}; }
QImage PdfPageCache::renderSync(const QString&, int, QSize) { return {}; }

#else

namespace {

constexpr qint64 kBudgetBytes = 256LL * 1024 * 1024;
// Hasta este tamaño se renderiza la página completa: el render con recorte de QtPdf
// (setScaledClipRect) desplaza el contenido 1-12 px según la posición del recorte.
// Solo con zoom extremo se cae a recortes (leve desfase aceptable frente a 100+ MB).
constexpr qint64 kFullPageMaxPixels = 24LL * 1000 * 1000;

QImage renderOnWhite(QPdfDocument& doc, int page, QSize size, QRect clip = {}) {
    if (page < 0 || page >= doc.pageCount() || size.isEmpty())
        return {};
    QImage rendered;
    if (clip.isNull() || clip == QRect(QPoint(0, 0), size)) {
        rendered = doc.render(page, size);
    } else {
        QPdfDocumentRenderOptions options;
        options.setScaledSize(size);
        options.setScaledClipRect(clip);
        rendered = doc.render(page, clip.size(), options);
    }
    if (rendered.isNull())
        return {};
    // Fondo blanco opaco: PDFs con transparencia no deben verse oscuros en temas oscuros.
    QImage out(rendered.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::white);
    QPainter p(&out);
    p.drawImage(0, 0, rendered);
    return out;
}

struct Job {
    QString path;
    int page = -1;
    QSize scaled;
    QRect clip;
};

QString tileKey(const QString& path, int page) {
    return path + QLatin1Char('|') + QString::number(page);
}

} // namespace

struct PdfPageCache::Impl {
    struct Entry {
        PdfPageCache::Tile tile;
        quint64 used = 0;
    };
    QMutex mutex;                    // protege entries / pending / bytes / tick
    QHash<QString, Entry> entries;   // último tile listo por página
    QHash<QString, Job> pending;     // tile encolado o en curso por página
    quint64 tick = 0;
    qint64 bytes = 0;

    std::mutex qMutex;
    std::condition_variable qCv;
    std::deque<Job> queue;
    bool stop = false;
    std::thread worker;

    void evict() {
        while (bytes > kBudgetBytes && entries.size() > 1) {
            auto victim = entries.begin();
            for (auto it = entries.begin(); it != entries.end(); ++it)
                if (it->used < victim->used)
                    victim = it;
            bytes -= victim->tile.image.sizeInBytes();
            entries.erase(victim);
        }
    }

    void shutdown() {
        {
            std::lock_guard<std::mutex> lock(qMutex);
            stop = true;
        }
        qCv.notify_all();
        if (worker.joinable())
            worker.join();
    }
};

PdfPageCache::PdfPageCache() : d(new Impl) {
    d->worker = std::thread([this] {
        std::unordered_map<std::string, std::unique_ptr<QPdfDocument>> docs;
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lock(d->qMutex);
                d->qCv.wait(lock, [this] { return d->stop || !d->queue.empty(); });
                if (d->stop)
                    break;
                job = d->queue.back(); // LIFO: lo último pedido es lo que se está mirando
                d->queue.pop_back();
            }
            auto& doc = docs[job.path.toStdString()];
            if (!doc) {
                doc = std::make_unique<QPdfDocument>();
                if (doc->load(job.path) != QPdfDocument::Error::None)
                    doc.reset();
            }
            const QImage image = doc ? renderOnWhite(*doc, job.page, job.scaled, job.clip) : QImage();
            const QString k = tileKey(job.path, job.page);
            {
                QMutexLocker lock(&d->mutex);
                const auto pend = d->pending.constFind(k);
                if (pend != d->pending.constEnd() && pend->scaled == job.scaled && pend->clip == job.clip)
                    d->pending.erase(pend);
                if (!image.isNull()) {
                    auto& e = d->entries[k];
                    d->bytes += image.sizeInBytes() - e.tile.image.sizeInBytes();
                    e.tile = {image, job.clip, job.scaled};
                    e.used = ++d->tick;
                    d->evict();
                }
            }
            if (!image.isNull()) {
                QMetaObject::invokeMethod(this, [this, p = job.path, pg = job.page] {
                    emit pageRendered(p, pg);
                }, Qt::QueuedConnection);
            }
        }
    });
    if (qApp)
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { d->shutdown(); });
}

PdfPageCache::~PdfPageCache() {
    d->shutdown();
    delete d;
}

PdfPageCache& PdfPageCache::instance() {
    static PdfPageCache cache;
    return cache;
}

PdfPageCache::Tile PdfPageCache::requestTile(const QString& path, int page, QSize scaled,
                                             QRect visibleClip) {
    if (path.isEmpty() || page < 0 || scaled.isEmpty() || visibleClip.isEmpty())
        return {};
    const QString k = tileKey(path, page);
    Tile have;
    {
        QMutexLocker lock(&d->mutex);
        auto it = d->entries.find(k);
        if (it != d->entries.end()) {
            it->used = ++d->tick;
            have = it->tile;
            if (have.scaled == scaled && have.clip.contains(visibleClip))
                return have;
        }
        const auto pend = d->pending.constFind(k);
        if (pend != d->pending.constEnd() && pend->scaled == scaled && pend->clip.contains(visibleClip))
            return have;
        // Margen alrededor de lo visible para que un paneo corto no dispare otro render.
        const QRect whole(QPoint(0, 0), scaled);
        const int mx = visibleClip.width() / 4, my = visibleClip.height() / 4;
        const QRect clip = qint64(scaled.width()) * scaled.height() <= kFullPageMaxPixels
                               ? whole
                               : visibleClip.adjusted(-mx, -my, mx, my).intersected(whole);
        if (clip.isEmpty())
            return have;
        const Job job{path, page, scaled, clip};
        d->pending.insert(k, job);
        std::lock_guard<std::mutex> qlock(d->qMutex);
        // Un pedido nuevo para la misma página deja obsoletos los encolados (zoom en curso).
        d->queue.erase(std::remove_if(d->queue.begin(), d->queue.end(),
                                      [&](const Job& j) { return j.path == path && j.page == page; }),
                       d->queue.end());
        d->queue.push_back(job);
    }
    d->qCv.notify_one();
    return have;
}

QImage PdfPageCache::renderSync(const QString& path, int page, QSize size) {
    QPdfDocument doc;
    if (doc.load(path) != QPdfDocument::Error::None)
        return {};
    return renderOnWhite(doc, page, size);
}

#endif

} // namespace finily
