#include "PdfPageCache.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QHash>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QPen>

#include <cmath>

#include <QPdfBookmarkModel>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#if __has_include(<QPdfLinkModel>)
#include <QPdfLinkModel>
#define FINILY_HAS_PDF_LINK_MODEL 1
#else
#define FINILY_HAS_PDF_LINK_MODEL 0
#endif
#include <QPdfSelection>
#include <QSet>
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#if defined(Q_OS_WIN)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(Q_OS_UNIX)
#include <unistd.h>
#endif

namespace finily {

void drawPdfPage(QPainter& p, const ImageItem& page, const Viewport& vp, double dpr,
                 const QRectF& visibleWorld) {
    auto drawFallback = [&] {
        const QImage ov = PdfPageCache::instance().cachedOverview(page.pdfSourcePath, page.pdfPageIndex);
        const QImage& fallback = !ov.isNull() ? ov : page.image;
        if (!fallback.isNull()) {
            p.save();
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.drawImage(page.rect, fallback);
            p.restore();
            return true;
        }
        return false;
    };
    if (page.pdfPageIndex < 0 || page.pdfSourcePath.isEmpty() || page.rect.width() <= 0.0
        || page.rect.height() <= 0.0 || vp.zoom <= 0.0 || dpr <= 0.0) {
        drawFallback();
        return;
    }
    if (!QFileInfo::exists(page.pdfSourcePath)) {
        if (!drawFallback()) {
            p.save();
            const QPen border(QColor(148, 163, 184), 2.0 / std::max(0.1, vp.zoom), Qt::DashLine);
            p.setPen(border);
            p.setBrush(QColor(248, 250, 252));
            p.drawRect(page.rect);
            p.setPen(QColor(71, 85, 105));
            QFont font = p.font();
            const double px = std::clamp(page.rect.width() * 0.032, 12.0, 28.0);
            font.setPixelSize(int(std::lround(px)));
            font.setWeight(QFont::Medium);
            p.setFont(font);
            const QString fileName = QFileInfo(page.pdfSourcePath).fileName();
            p.drawText(page.rect.adjusted(24.0, 24.0, -24.0, -24.0),
                       Qt::AlignCenter | Qt::TextWordWrap,
                       QStringLiteral("PDF no encontrado\n%1").arg(fileName));
            p.restore();
        }
        return;
    }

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
    if (tile.image.isNull() || tile.scaled.isEmpty()) {
        drawFallback();
        return;
    }

    // Dónde cae el píxel (0,0) del tile, en coordenadas de mundo.
    const double tx = page.rect.left() + tile.clip.x() * page.rect.width() / tile.scaled.width();
    const double ty = page.rect.top() + tile.clip.y() * page.rect.height() / tile.scaled.height();
    if (tile.scaled == scaled) {
        if (!tile.clip.contains(clip))
            drawFallback();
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
        drawFallback();
        // Tile de otra escala (justo tras un zoom): provisional, reescalado, hasta que llegue el exacto.
        p.drawImage(QRectF(tx, ty, tile.clip.width() * page.rect.width() / tile.scaled.width(),
                           tile.clip.height() * page.rect.height() / tile.scaled.height()),
                    tile.image);
    }
}

namespace {

constexpr qint64 kBudgetBytes = 128LL * 1024 * 1024;
constexpr int kMaxThumbs = 96;

qint64 totalMemoryBytes() {
#if defined(Q_OS_WIN)
    MEMORYSTATUSEX st{};
    st.dwLength = sizeof(st);
    return GlobalMemoryStatusEx(&st) ? qint64(st.ullTotalPhys) : 0;
#elif defined(_SC_PHYS_PAGES)
    return qint64(sysconf(_SC_PHYS_PAGES)) * qint64(sysconf(_SC_PAGESIZE));
#else
    return 0;
#endif
}
// Hasta este tamaño se renderiza la página completa: el render con recorte de QtPdf
// (setScaledClipRect) desplaza el contenido 1-12 px según la posición del recorte.
// Solo con zoom extremo se cae a recortes (leve desfase aceptable frente a 100+ MB).
constexpr qint64 kFullPageMaxPixels = 16LL * 1000 * 1000;
constexpr size_t kMaxWorkerDocs = 4;
constexpr size_t kMaxSyncDocs = 2;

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
    bool isThumbnail = false;
};

QString tileKey(const QString& path, int page) {
    return path + QLatin1Char('|') + QString::number(page);
}

} // namespace

struct SyncDocEntry {
    std::unique_ptr<QPdfDocument> doc;
    quint64 used = 0;
};

struct SyncDocPool {
    std::mutex mutex;
    std::unordered_map<std::string, SyncDocEntry> docs;
    QHash<QString, QVector<PdfLinkItem>> linksCache;
    QHash<QString, QVector<PdfBookmarkItem>> bookmarksCache;
    quint64 tick = 0;

    QPdfDocument* acquireLocked(const QString& path) {
        const std::string key = path.toStdString();
        auto it = docs.find(key);
        if (it == docs.end()) {
            if (docs.size() >= kMaxSyncDocs) {
                auto victim = docs.begin();
                for (auto cur = docs.begin(); cur != docs.end(); ++cur)
                    if (cur->second.used < victim->second.used)
                        victim = cur;
                docs.erase(victim);
            }
            auto doc = std::make_unique<QPdfDocument>();
            if (doc->load(path) != QPdfDocument::Error::None)
                return nullptr;
            it = docs.emplace(key, SyncDocEntry{std::move(doc), ++tick}).first;
        } else {
            it->second.used = ++tick;
        }
        return it->second.doc.get();
    }
};

struct PdfPageCache::Impl {
    SyncDocPool syncPool;
    struct Entry {
        PdfPageCache::Tile tile;
        QImage overview;
        quint64 used = 0;
    };
    struct ThumbEntry {
        QImage image;
        quint64 used = 0;
    };
    QMutex mutex;                    // protege entries / pending / thumbs / bytes / tick
    QHash<QString, Entry> entries;   // último tile listo por página
    QHash<QString, Job> pending;     // tile encolado o en curso por página
    QHash<QString, ThumbEntry> thumbs;
    QSet<QString> thumbPending;
    quint64 tick = 0;
    qint64 bytes = 0;
    const PdfPageCache::Limits limits = PdfPageCache::limitsFor(totalMemoryBytes());

    std::mutex qMutex;
    std::condition_variable qCv;
    std::condition_variable evictCv;
    std::deque<Job> queue;           // prioridad alta: tiles del lienzo visible
    std::deque<Job> thumbQueue;      // prioridad baja: miniaturas del panel lateral
    QSet<QString> evictPaths;
    bool stop = false;
    std::thread worker;

    void evict() {
        while (bytes > limits.bytes && entries.size() > 1) {
            auto victim = entries.begin();
            for (auto it = entries.begin(); it != entries.end(); ++it)
                if (it->used < victim->used)
                    victim = it;
            bytes -= victim->tile.image.sizeInBytes();
            bytes -= victim->overview.sizeInBytes();
            entries.erase(victim);
        }
        while (thumbs.size() > limits.thumbs) {
            auto victim = thumbs.begin();
            for (auto it = thumbs.begin(); it != thumbs.end(); ++it)
                if (it->used < victim->used)
                    victim = it;
            thumbs.erase(victim);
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
        struct OpenDoc {
            std::unique_ptr<QPdfDocument> doc;
            quint64 used = 0;
        };
        std::unordered_map<std::string, OpenDoc> docs;
        quint64 docTick = 0;
        for (;;) {
            Job job;
            QSet<QString> toEvict;
            {
                std::unique_lock<std::mutex> lock(d->qMutex);
                d->qCv.wait(lock, [this] {
                    return d->stop || !d->evictPaths.isEmpty()
                        || !d->queue.empty() || !d->thumbQueue.empty();
                });
                if (d->stop) {
                    d->evictPaths.clear();
                    d->evictCv.notify_all();
                    break;
                }
                if (!d->evictPaths.isEmpty()) {
                    toEvict = std::move(d->evictPaths);
                    d->evictPaths.clear();
                } else if (!d->queue.empty()) {
                    job = d->queue.back(); // LIFO: lo último pedido en el lienzo
                    d->queue.pop_back();
                } else {
                    job = d->thumbQueue.back(); // LIFO: lo visible al hacer scroll en el panel
                    d->thumbQueue.pop_back();
                }
            }
            if (!toEvict.isEmpty()) {
                for (auto it = docs.begin(); it != docs.end();) {
                    const QString docPath = QString::fromStdString(it->first);
#ifdef Q_OS_WIN
                    const bool match = std::any_of(toEvict.cbegin(), toEvict.cend(), [&](const QString& ep) {
                        return docPath.compare(ep, Qt::CaseInsensitive) == 0;
                    });
#else
                    const bool match = toEvict.contains(docPath);
#endif
                    if (match)
                        it = docs.erase(it);
                    else
                        ++it;
                }
                d->evictCv.notify_all();
                continue;
            }
            const std::string key = job.path.toStdString();
            QPdfDocument* doc = nullptr;
            auto it = docs.find(key);
            if (it == docs.end()) {
                if (docs.size() >= kMaxWorkerDocs) {
                    auto victim = docs.begin();
                    for (auto cur = docs.begin(); cur != docs.end(); ++cur)
                        if (cur->second.used < victim->second.used)
                            victim = cur;
                    docs.erase(victim);
                }
                auto loaded = std::make_unique<QPdfDocument>();
                if (loaded->load(job.path) == QPdfDocument::Error::None) {
                    doc = loaded.get();
                    docs.emplace(key, OpenDoc{std::move(loaded), ++docTick});
                }
            } else {
                it->second.used = ++docTick;
                doc = it->second.doc.get();
            }
            const QImage image = doc ? renderOnWhite(*doc, job.page, job.scaled, job.clip) : QImage();
            const QString k = tileKey(job.path, job.page);
            if (job.isThumbnail) {
                {
                    QMutexLocker lock(&d->mutex);
                    d->thumbPending.remove(k);
                    if (!image.isNull()) {
                        auto& t = d->thumbs[k];
                        t.image = image;
                        t.used = ++d->tick;
                        d->evict();
                    }
                }
                if (!image.isNull()) {
                    QMetaObject::invokeMethod(this, [this, p = job.path, pg = job.page] {
                        emit thumbnailRendered(p, pg);
                    }, Qt::QueuedConnection);
                }
            } else {
                {
                    QMutexLocker lock(&d->mutex);
                    const auto pend = d->pending.constFind(k);
                    if (pend != d->pending.constEnd() && pend->scaled == job.scaled && pend->clip == job.clip)
                        d->pending.erase(pend);
                    if (!image.isNull()) {
                        auto& e = d->entries[k];
                        d->bytes += image.sizeInBytes() - e.tile.image.sizeInBytes();
                        e.tile = {image, job.clip, job.scaled};
                        if (job.clip == QRect(QPoint(0, 0), job.scaled)) {
                            const int maxDim = std::max(image.width(), image.height());
                            const QImage nextOv = (maxDim > 1600)
                                ? image.scaled(1600, 1600, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                                : image;
                            if (!nextOv.isNull()
                                && (e.overview.isNull() || nextOv.width() > e.overview.width())) {
                                d->bytes += nextOv.sizeInBytes() - e.overview.sizeInBytes();
                                e.overview = nextOv;
                            }
                        }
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
        }
    });
    if (qApp) {
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { shutdown(); });
        qAddPostRoutine([] {
            PdfPageCache::instance().shutdown();
        });
    }
}

PdfPageCache::~PdfPageCache() {
    shutdown();
    delete d;
}

PdfPageCache::Limits PdfPageCache::limitsFor(qint64 totalMemoryBytes) {
    // Un equipo "de 4 GB" anuncia algo menos; 4,5 deja margen. 0 = no se sabe.
    const bool modest = totalMemoryBytes > 0 && totalMemoryBytes <= 4608LL * 1024 * 1024;
    return modest ? Limits{kBudgetBytes / 2, kMaxThumbs / 2} : Limits{kBudgetBytes, kMaxThumbs};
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

QImage PdfPageCache::cachedOverview(const QString& path, int page) const {
    if (path.isEmpty() || page < 0)
        return {};
    const QString k = tileKey(path, page);
    QMutexLocker lock(&d->mutex);
    const auto it = d->entries.constFind(k);
    if (it == d->entries.constEnd())
        return {};
    if (!it->overview.isNull())
        return it->overview;
    if (!it->tile.image.isNull() && it->tile.clip == QRect(QPoint(0, 0), it->tile.scaled))
        return it->tile.image;
    return {};
}

QImage PdfPageCache::requestThumbnail(const QString& path, int page, QSize size) {
    if (path.isEmpty() || page < 0 || size.isEmpty())
        return {};
    const QString k = tileKey(path, page);
    {
        QMutexLocker lock(&d->mutex);
        if (auto it = d->thumbs.find(k); it != d->thumbs.end()) {
            it->used = ++d->tick;
            return it->image;
        }
        if (d->thumbPending.contains(k))
            return {};
        d->thumbPending.insert(k);
        std::lock_guard<std::mutex> qlock(d->qMutex);
        // Cap pending thumbnail queue so fast scrolling keeps only the latest visible items.
        if (d->thumbQueue.size() >= 24) {
            const Job dropped = d->thumbQueue.front();
            d->thumbQueue.pop_front();
            d->thumbPending.remove(tileKey(dropped.path, dropped.page));
        }
        d->thumbQueue.push_back(Job{path, page, size, QRect(), true});
    }
    d->qCv.notify_one();
    return {};
}

QImage PdfPageCache::renderSync(const QString& path, int page, QSize size) {
    if (path.isEmpty() || page < 0 || size.isEmpty())
        return {};
    auto& pool = PdfPageCache::instance().d->syncPool;
    std::lock_guard<std::mutex> lock(pool.mutex);
    QPdfDocument* doc = pool.acquireLocked(path);
    return doc ? renderOnWhite(*doc, page, size) : QImage();
}

QImage PdfPageCache::renderCropSync(const QString& path, int page, const QRectF& normRect,
                                    int targetCropMaxPx) {
    if (path.isEmpty() || page < 0 || targetCropMaxPx < 32)
        return {};
    const QRectF nr = normRect.intersected(QRectF(0.0, 0.0, 1.0, 1.0));
    if (nr.width() <= 1e-4 || nr.height() <= 1e-4)
        return {};
    auto& pool = PdfPageCache::instance().d->syncPool;
    std::lock_guard<std::mutex> lock(pool.mutex);
    QPdfDocument* doc = pool.acquireLocked(path);
    if (!doc || page >= doc->pageCount())
        return {};
    const QSizeF ptSize = doc->pagePointSize(page);
    if (ptSize.width() <= 0.0 || ptSize.height() <= 0.0)
        return {};

    // Calcular la escala para que el recorte tenga `targetCropMaxPx` en su lado mayor (alta nitidez).
    const double cropPtW = nr.width() * ptSize.width();
    const double cropPtH = nr.height() * ptSize.height();
    const double desiredScale = double(targetCropMaxPx) / std::max(1.0, std::max(cropPtW, cropPtH));
    const double scale = std::clamp(desiredScale, 2.0, 8.0);
    const QSize fullSize(std::max(1, int(std::lround(ptSize.width() * scale))),
                         std::max(1, int(std::lround(ptSize.height() * scale))));
    const QRect clip = QRectF(nr.left() * fullSize.width(),
                              nr.top() * fullSize.height(),
                              nr.width() * fullSize.width(),
                              nr.height() * fullSize.height())
                           .toAlignedRect()
                           .intersected(QRect(QPoint(0, 0), fullSize));
    if (clip.width() < 2 || clip.height() < 2)
        return {};

    // Hasta 20M px renderizamos página completa y recortamos exacto (0 desplazamiento);
    // por encima usamos setScaledClipRect con el recorte exacto para no gastar RAM.
    const qint64 fullPixels = qint64(fullSize.width()) * qint64(fullSize.height());
    if (fullPixels <= 20LL * 1000 * 1000) {
        const QImage full = renderOnWhite(*doc, page, fullSize);
        return full.isNull() ? QImage() : full.copy(clip);
    }
    return renderOnWhite(*doc, page, fullSize, clip);
}

QVector<PdfLinkItem> PdfPageCache::linksForPage(const QString& path, int page) {
    if (path.isEmpty() || page < 0)
        return {};
    const QString key = tileKey(path, page);
    auto& pool = PdfPageCache::instance().d->syncPool;
    std::lock_guard<std::mutex> lock(pool.mutex);
    if (const auto it = pool.linksCache.constFind(key); it != pool.linksCache.constEnd())
        return it.value();

    QVector<PdfLinkItem> out;
#if FINILY_HAS_PDF_LINK_MODEL
    if (QPdfDocument* doc = pool.acquireLocked(path); doc && page < doc->pageCount()) {
        const QSizeF ptSize = doc->pagePointSize(page);
        if (ptSize.width() > 0.0 && ptSize.height() > 0.0) {
            QPdfLinkModel model;
            model.setDocument(doc);
            model.setPage(page);
            const int rows = model.rowCount(QModelIndex());
            out.reserve(rows);
            for (int r = 0; r < rows; ++r) {
                const QModelIndex idx = model.index(r, 0);
                const QRectF rectPt = model.data(idx, int(QPdfLinkModel::Role::Rectangle)).toRectF();
                if (!rectPt.isValid() || rectPt.width() <= 0.0 || rectPt.height() <= 0.0)
                    continue;
                PdfLinkItem item;
                item.rectNorm = QRectF(
                    std::clamp(rectPt.left() / ptSize.width(), 0.0, 1.0),
                    std::clamp(rectPt.top() / ptSize.height(), 0.0, 1.0),
                    std::clamp(rectPt.width() / ptSize.width(), 0.0, 1.0),
                    std::clamp(rectPt.height() / ptSize.height(), 0.0, 1.0));
                item.targetPage = model.data(idx, int(QPdfLinkModel::Role::Page)).toInt();
                item.url = model.data(idx, int(QPdfLinkModel::Role::Url)).toUrl();
                const QPointF locPt = model.data(idx, int(QPdfLinkModel::Role::Location)).toPointF();
                if (item.targetPage >= 0 && item.targetPage < doc->pageCount()) {
                    const QSizeF dstPt = doc->pagePointSize(item.targetPage);
                    if (dstPt.width() > 0.0 && dstPt.height() > 0.0) {
                        item.targetLocationNorm = QPointF(
                            std::clamp(locPt.x() / dstPt.width(), 0.0, 1.0),
                            std::clamp(locPt.y() / dstPt.height(), 0.0, 1.0));
                    }
                }
                if (item.targetPage >= 0 || item.url.isValid())
                    out.append(item);
            }
        }
    }
#endif
    if (pool.linksCache.size() >= 256)
        pool.linksCache.clear();
    pool.linksCache.insert(key, out);
    return out;
}

QVector<PdfBookmarkItem> PdfPageCache::bookmarksFor(const QString& path) {
    if (path.isEmpty())
        return {};
    auto& pool = PdfPageCache::instance().d->syncPool;
    std::lock_guard<std::mutex> lock(pool.mutex);
    if (const auto it = pool.bookmarksCache.constFind(path); it != pool.bookmarksCache.constEnd())
        return it.value();

    QVector<PdfBookmarkItem> out;
    if (QPdfDocument* doc = pool.acquireLocked(path)) {
        // 1. Marcadores / Outlines nativos del PDF
        QPdfBookmarkModel model;
        model.setDocument(doc);
        std::function<void(const QModelIndex&, int)> walk = [&](const QModelIndex& parent, int level) {
            const int rows = model.rowCount(parent);
            for (int r = 0; r < rows; ++r) {
                const QModelIndex idx = model.index(r, 0, parent);
                const QString title = model.data(idx, int(QPdfBookmarkModel::Role::Title)).toString().trimmed();
                const int page = model.data(idx, int(QPdfBookmarkModel::Role::Page)).toInt();
                if (!title.isEmpty() && page >= 0 && page < doc->pageCount())
                    out.append(PdfBookmarkItem{title, page, std::clamp(level, 0, 4)});
                if (model.hasChildren(idx) && level < 4)
                    walk(idx, level + 1);
            }
        };
        walk(QModelIndex(), 0);

#if FINILY_HAS_PDF_LINK_MODEL
        // 2. Fallback inteligente: muchos PDFs educativos (Canva, GoodNotes, PPT, apuntes)
        // no traen Outlines, sino un índice armado con links internos en las primeras páginas.
        // Extraemos esos links y su texto visible para poblar el Índice automáticamente.
        if (out.isEmpty() && doc->pageCount() > 1) {
            const int scanPages = std::min(6, doc->pageCount());
            QHash<int, QString> byTargetPage;
            QVector<int> order;
            QPdfLinkModel linkModel;
            linkModel.setDocument(doc);

            auto undoublePdfText = [](const QString& input) -> QString {
                // Canva y otros editores exportan títulos con contorno/sombra como dos capas de texto
                // idénticas superpuestas ("11.. BBIIOOLLOOGGIIAA" o "3. EEUUCCAARRIIOOTTAAS").
                // Usamos conteo codicioso de pares adyacentes idénticos para manejar también longitudes
                // impares cuando el recorte del enlace pierde 1 carácter al borde.
                const QString trimmed = input.simplified();
                auto collapseIfDoubled = [](const QString& w, bool forceShortPairs) -> QString {
                    if (w.size() < 2)
                        return w;
                    int pairedChars = 0;
                    int pairCount = 0;
                    for (int i = 0; i < w.size();) {
                        if (i + 1 < w.size() && w[i] == w[i + 1]) {
                            pairedChars += 2;
                            ++pairCount;
                            i += 2;
                        } else {
                            ++i;
                        }
                    }
                    const bool isLongDoubled = (w.size() >= 4 && pairCount >= 2 && pairedChars * 10 >= w.size() * 7);
                    const bool isShortDoubled = (forceShortPairs && w.size() >= 2 && (w.size() % 2) == 0 && pairedChars == w.size());
                    if (!isLongDoubled && !isShortDoubled)
                        return w;
                    QString out;
                    out.reserve(w.size() / 2 + 2);
                    for (int i = 0; i < w.size();) {
                        out.append(w[i]);
                        if (i + 1 < w.size() && w[i] == w[i + 1])
                            i += 2;
                        else
                            ++i;
                    }
                    return out;
                };

                const QStringList parts = trimmed.split(QLatin1Char(' '), Qt::SkipEmptyParts);
                if (parts.isEmpty())
                    return trimmed;

                // Detectar si la línea contiene palabras largas claramente duplicadas (ej. Canva outline)
                int doubledLongWords = 0;
                int totalLongWords = 0;
                for (const QString& w : parts) {
                    if (w.size() < 4)
                        continue;
                    ++totalLongWords;
                    if (collapseIfDoubled(w, false) != w)
                        ++doubledLongWords;
                }
                if (doubledLongWords == 0)
                    return trimmed;

                const bool lineMostlyDoubled = (totalLongWords > 0 && doubledLongWords * 2 >= totalLongWords);
                QStringList fixed;
                fixed.reserve(parts.size());
                for (const QString& w : parts)
                    fixed.append(collapseIfDoubled(w, lineMostlyDoubled));
                return fixed.join(QLatin1Char(' '));
            };

            auto startsWithSectionNum = [](const QString& s) {
                int i = 0;
                while (i < s.size() && s[i].isDigit())
                    ++i;
                return i > 0 && i <= 3 && i < s.size() && (s[i] == QLatin1Char('.') || s[i] == QLatin1Char(')') || s[i] == QLatin1Char('-'));
            };

            auto extractHeadingFromPage = [&](int targetPg) -> QString {
                const QString all = doc->getAllText(targetPg).text();
                const QStringList lines = all.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                QString fallback;
                int checked = 0;
                for (const QString& rawLine : lines) {
                    const QString clean = undoublePdfText(rawLine);
                    if (clean.size() < 3 || clean.size() > 80)
                        continue;
                    // Priorizar encabezados numerados del tipo "1. BIOLOGÍA", "7. SIST. CIRCULATORIO"
                    if (startsWithSectionNum(clean))
                        return clean.left(58);
                    if (fallback.isEmpty())
                        fallback = clean.left(58);
                    if (++checked >= 8)
                        break;
                }
                return fallback;
            };

            for (int p = 0; p < scanPages; ++p) {
                linkModel.setPage(p);
                const int rows = linkModel.rowCount(QModelIndex());
                if (rows <= 0)
                    continue;
                for (int r = 0; r < rows; ++r) {
                    const QModelIndex idx = linkModel.index(r, 0);
                    const int dst = linkModel.data(idx, int(QPdfLinkModel::Role::Page)).toInt();
                    if (dst < 0 || dst >= doc->pageCount() || dst == p)
                        continue;
                    const QRectF rectPt = linkModel.data(idx, int(QPdfLinkModel::Role::Rectangle)).toRectF();
                    QString linkLabel;
                    if (rectPt.isValid()) {
                        linkLabel = undoublePdfText(
                            doc->getSelection(p, rectPt.topLeft(), rectPt.bottomRight()).text());
                        if (linkLabel.size() < 3) {
                            const QRectF pad = rectPt.adjusted(-6.0, -3.0, 6.0, 3.0);
                            linkLabel = undoublePdfText(
                                doc->getSelection(p, pad.topLeft(), pad.bottomRight()).text());
                        }
                    }
                    const QString pageHeading = extractHeadingFromPage(dst);
                    // Preferir el encabezado completo de la página destino si el texto del rectángulo
                    // del link quedó truncado/cortado a mitad de palabra (ej. "O - EXCRETOR 7", "S 1").
                    QString label = linkLabel;
                    const bool linkLooksCut = label.size() < 5
                        || (!startsWithSectionNum(label) && startsWithSectionNum(pageHeading))
                        || (startsWithSectionNum(pageHeading) && pageHeading.size() > label.size() + 3);
                    if (!pageHeading.isEmpty() && (label.isEmpty() || linkLooksCut))
                        label = pageHeading;
                    if (label.size() > 56)
                        label = label.left(55) + QStringLiteral("…");
                    if (label.isEmpty())
                        label = QStringLiteral("Sección · Pág. %1").arg(dst + 1);

                    if (!byTargetPage.contains(dst)) {
                        byTargetPage.insert(dst, label);
                        order.append(dst);
                    } else if (byTargetPage[dst].startsWith(QStringLiteral("Sección ·")) && !label.startsWith(QStringLiteral("Sección ·"))) {
                        byTargetPage[dst] = label;
                    }
                }
            }
            std::sort(order.begin(), order.end());
            out.reserve(order.size());
            for (int dst : order)
                out.append(PdfBookmarkItem{byTargetPage.value(dst), dst, 0});
        }
#endif
    }
    if (pool.bookmarksCache.size() >= 16)
        pool.bookmarksCache.clear();
    pool.bookmarksCache.insert(path, out);
    return out;
}

QVector<QRectF> PdfPageCache::textSelectionRects(const QString& path, int page,
                                                 const QPointF& startNorm,
                                                 const QPointF& endNorm) {
    QVector<QRectF> out;
    if (path.isEmpty() || page < 0)
        return out;
    auto& pool = PdfPageCache::instance().d->syncPool;
    std::lock_guard<std::mutex> lock(pool.mutex);
    QPdfDocument* doc = pool.acquireLocked(path);
    if (!doc || page >= doc->pageCount())
        return out;
    const QSizeF ptSize = doc->pagePointSize(page);
    if (ptSize.width() <= 0.0 || ptSize.height() <= 0.0)
        return out;

    const QPointF p1(std::clamp(startNorm.x(), 0.0, 1.0) * ptSize.width(),
                     std::clamp(startNorm.y(), 0.0, 1.0) * ptSize.height());
    const QPointF p2(std::clamp(endNorm.x(), 0.0, 1.0) * ptSize.width(),
                     std::clamp(endNorm.y(), 0.0, 1.0) * ptSize.height());
    QPdfSelection sel = doc->getSelection(page, p1, p2);
    if ((!sel.isValid() || sel.text().trimmed().isEmpty()) && std::abs(p1.y() - p2.y()) < 10.0) {
        // Pequeña tolerancia vertical solo en arrastres de un renglón (en multi-renglón min/max cruzaría esquinas).
        const QPointF lo(std::min(p1.x(), p2.x()), std::max(0.0, std::min(p1.y(), p2.y()) - 4.0));
        const QPointF hi(std::max(p1.x(), p2.x()), std::min(ptSize.height(), std::max(p1.y(), p2.y()) + 4.0));
        sel = doc->getSelection(page, lo, hi);
    }
    if (!sel.isValid() || sel.text().trimmed().isEmpty())
        return out;

    QVector<QRectF> raw;
    const auto polys = sel.bounds();
    raw.reserve(polys.size());
    for (const QPolygonF& poly : polys) {
        const QRectF r = poly.boundingRect();
        if (!r.isValid() || r.width() <= 0.5 || r.height() <= 0.5)
            continue;
        const QRectF norm(
            std::clamp(r.left() / ptSize.width(), 0.0, 1.0),
            std::clamp(r.top() / ptSize.height(), 0.0, 1.0),
            std::clamp(r.width() / ptSize.width(), 0.0, 1.0),
            std::clamp(r.height() / ptSize.height(), 0.0, 1.0));
        // Descarta cajas degeneradas o gigantes (p. ej. objetos no-texto).
        if (norm.width() <= 1e-4 || norm.height() <= 1e-4 || norm.height() > 0.25)
            continue;
        raw.append(norm);
    }
    if (raw.isEmpty())
        return out;

    // Agrupar cajas de palabras en renglones sin cruzar entre columnas distintas.
    std::sort(raw.begin(), raw.end(), [](const QRectF& a, const QRectF& b) {
        const double minH = std::min(a.height(), b.height());
        if (std::abs(a.center().y() - b.center().y()) <= minH * 0.45)
            return a.left() < b.left();
        return a.center().y() < b.center().y();
    });

    out.reserve(raw.size());
    for (const QRectF& box : raw) {
        bool merged = false;
        for (QRectF& line : out) {
            const double minH = std::min(line.height(), box.height());
            const double maxH = std::max(line.height(), box.height());
            const double overlapY = std::min(line.bottom(), box.bottom())
                                    - std::max(line.top(), box.top());
            const bool sameLine = (overlapY >= minH * 0.50)
                                  || (std::abs(line.center().y() - box.center().y()) <= minH * 0.40);
            if (!sameLine)
                continue;
            const double gapX = std::max(box.left() - line.right(), line.left() - box.right());
            // Tope de separación horizontal para no unir columnas paralelas en láminas multi-columna.
            if (gapX <= maxH * 2.5) {
                line = line.united(box);
                merged = true;
                break;
            }
        }
        if (!merged)
            out.append(box);
    }
    return out;
}

void PdfPageCache::shutdown() {
    d->shutdown();
    std::lock_guard<std::mutex> lock(d->syncPool.mutex);
    d->syncPool.docs.clear();
    d->syncPool.linksCache.clear();
    d->syncPool.bookmarksCache.clear();
}

void PdfPageCache::evictPath(const QString& path) {
    if (path.isEmpty())
        return;
    const QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    auto matchesPrefix = [&](const QString& key) {
#ifdef Q_OS_WIN
        return key.startsWith(path + QLatin1Char('|'), Qt::CaseInsensitive)
            || key.startsWith(clean + QLatin1Char('|'), Qt::CaseInsensitive);
#else
        return key.startsWith(path + QLatin1Char('|'))
            || key.startsWith(clean + QLatin1Char('|'));
#endif
    };
    auto matchesPath = [&](const QString& other) {
#ifdef Q_OS_WIN
        return other.compare(path, Qt::CaseInsensitive) == 0
            || QDir::cleanPath(other).compare(clean, Qt::CaseInsensitive) == 0;
#else
        return other == path || QDir::cleanPath(other) == clean;
#endif
    };

    {
        QMutexLocker lock(&d->mutex);
        for (auto it = d->entries.begin(); it != d->entries.end();) {
            if (matchesPrefix(it.key())) {
                d->bytes -= it->tile.image.sizeInBytes();
                d->bytes -= it->overview.sizeInBytes();
                it = d->entries.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = d->pending.begin(); it != d->pending.end();) {
            if (matchesPrefix(it.key()))
                it = d->pending.erase(it);
            else
                ++it;
        }
        for (auto it = d->thumbs.begin(); it != d->thumbs.end();) {
            if (matchesPrefix(it.key()))
                it = d->thumbs.erase(it);
            else
                ++it;
        }
        for (auto it = d->thumbPending.begin(); it != d->thumbPending.end();) {
            if (matchesPrefix(*it))
                it = d->thumbPending.erase(it);
            else
                ++it;
        }
    }

    {
        std::unique_lock<std::mutex> qlock(d->qMutex);
        auto pruneQueue = [&](std::deque<Job>& q) {
            q.erase(std::remove_if(q.begin(), q.end(), [&](const Job& j) { return matchesPath(j.path); }),
                    q.end());
        };
        pruneQueue(d->queue);
        pruneQueue(d->thumbQueue);
        if (!d->stop) {
            d->evictPaths.insert(path);
            if (clean != path)
                d->evictPaths.insert(clean);
            d->qCv.notify_one();
            if (std::this_thread::get_id() != d->worker.get_id()) {
                d->evictCv.wait(qlock, [this] { return d->stop || d->evictPaths.isEmpty(); });
            }
        }
    }

    {
        auto& pool = d->syncPool;
        std::lock_guard<std::mutex> slock(pool.mutex);
        for (auto it = pool.docs.begin(); it != pool.docs.end();) {
            if (matchesPath(QString::fromStdString(it->first)))
                it = pool.docs.erase(it);
            else
                ++it;
        }
        for (auto it = pool.bookmarksCache.begin(); it != pool.bookmarksCache.end();) {
            if (matchesPath(it.key()))
                it = pool.bookmarksCache.erase(it);
            else
                ++it;
        }
        for (auto it = pool.linksCache.begin(); it != pool.linksCache.end();) {
            if (matchesPrefix(it.key()))
                it = pool.linksCache.erase(it);
            else
                ++it;
        }
    }
}

} // namespace finily
