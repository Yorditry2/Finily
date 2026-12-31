#include "CanvasWidget.h"
#include "CanvasWidgetInternal.h"
#include "GpuCanvasSurface.h"
#include "PointerLibrary.h"
#include "core/ShapeProtocols.h"
#include "editor/EditorTheme.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/LassoEngine.h"
#include "engine/LiveStroke.h"
#include "engine/MathRenderEngine.h"
#include "engine/PdfEngine.h"
#include "engine/PdfPageCache.h"
#include "engine/PageBackdrop.h"
#include "engine/TextEngine.h"

#include <QScopeGuard>
#include <QBuffer>
#include <QElapsedTimer>
#include <QMovie>
#include <QPaintEvent>
#include <QScreen>
#include <QWindow>
#include <QtGlobal>
#include <QPainter>
#include <QPainterPath>
#include <QtMath>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace finily {

namespace {

constexpr double kPi = 3.14159265358979323846;

bool hasPdfBackground(const QVector<ImageItem>& images) {
    return std::any_of(images.cbegin(), images.cend(), [](const ImageItem& img) {
        return img.isPdfPage && !img.rect.isEmpty();
    });
}

bool hasSelectedHighlightStroke(const QVector<Stroke>& strokes, const QSet<QString>& selectedIds) {
    if (selectedIds.isEmpty())
        return false;
    return std::any_of(strokes.cbegin(), strokes.cend(), [&](const Stroke& stroke) {
        return selectedIds.contains(stroke.id) && stroke.tool == ToolType::Highlighter;
    });
}

// Un relleno viaja con lo elegido si no está bloqueado y todo su contorno (también desbloqueado) lo está.
bool shadeFollows(const ShapeItem& s, const QSet<QString>& selectedIds,
                  const QVector<ShapeItem>& shapes) {
    if (s.kind != ShapeKind::ShadedRegion || s.locked || s.shadeBoundary.isEmpty()
        || selectedIds.isEmpty())
        return false;
    for (auto it = s.shadeBoundary.keyBegin(); it != s.shadeBoundary.keyEnd(); ++it) {
        if (!selectedIds.contains(*it))
            return false;
        for (const auto& candidate : shapes) {
            if (candidate.id == *it && candidate.locked)
                return false;
        }
    }
    return true;
}

bool isRigidlyAttachedToSelected(const ShapeItem& sh, const QSet<QString>& selectedIds) {
    if (sh.locked || selectedIds.isEmpty() || sh.attachments.isEmpty())
        return false;
    const bool attachableKind = (sh.kind == ShapeKind::AngleMarker
                                 || sh.kind == ShapeKind::RightAngle
                                 || isEdgeMark(sh)
                                 || isHighlightOverlay(sh));
    if (!attachableKind)
        return false;
    return std::all_of(sh.attachments.cbegin(), sh.attachments.cend(),
                       [&](const ShapeAttachment& att) {
                           return !att.targetId.isEmpty() && selectedIds.contains(att.targetId);
                       });
}

QSet<QString> effectiveSelectedShapes(const QSet<QString>& multiIds, const QString& singleId) {
    QSet<QString> out = multiIds;
    if (!singleId.isEmpty())
        out.insert(singleId);
    return out;
}

bool hasSelectedShadedRegion(const QVector<ShapeItem>& shapes,
                             const QSet<QString>& selectedIds,
                             const QString& selectedShapeId) {
    if (selectedIds.isEmpty() && selectedShapeId.isEmpty())
        return false;
    const QSet<QString> effective = effectiveSelectedShapes(selectedIds, selectedShapeId);
    return std::any_of(shapes.cbegin(), shapes.cend(), [&](const ShapeItem& shape) {
        return shadeFollows(shape, effective, shapes)
            || (effective.contains(shape.id) && shape.kind == ShapeKind::ShadedRegion);
    });
}

void blitImageRegion(QPainter& p, const QImage& img, const QRect& dirty, double dpr,
                     bool opaque = true) {
    if (img.isNull() || dirty.isEmpty())
        return;
    const QRectF src(dirty.left() * dpr, dirty.top() * dpr,
                     dirty.width() * dpr, dirty.height() * dpr);
    // Cache opaca (WA_OpaquePaintEvent): Source evita leer el destino al mezclar.
    // Capas con transparencia (m_hlInk) DEBEN mezclarse con SourceOver: con Source
    // borran el fondo y el lienzo queda transparente (pantalla negra en Wayland).
    p.save();
    p.setCompositionMode(opaque ? QPainter::CompositionMode_Source
                                : QPainter::CompositionMode_SourceOver);
    p.drawImage(QRectF(dirty), img, src);
    p.restore();
}

qint64 steadyUs() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

double percentile(QVector<double> v, double q) {
    if (v.isEmpty())
        return 0.0;
    std::sort(v.begin(), v.end());
    return v[qsizetype(std::clamp(q * double(v.size() - 1) + 0.5, 0.0, double(v.size() - 1)))];
}

QString traceStats(const char* name, const QVector<double>& v) {
    if (v.isEmpty())
        return QStringLiteral("%1: n/a").arg(QLatin1String(name));
    double sum = 0.0, mx = 0.0;
    for (double x : v) {
        sum += x;
        mx = std::max(mx, x);
    }
    return QStringLiteral("%1: avg %2 p95 %3 max %4")
        .arg(QLatin1String(name))
        .arg(sum / double(v.size()), 0, 'f', 2)
        .arg(percentile(v, 0.95), 0, 'f', 2)
        .arg(mx, 0, 'f', 2);
}

} // namespace

void CanvasWidget::syncAnimatedImagePlayers() {
    const uint64_t rev = m_doc.revision();
    const int pg = m_doc.currentPageIndex();
    if (rev == m_animatedSyncRev && pg == m_animatedSyncPage)
        return;
    m_animatedSyncRev = rev;
    m_animatedSyncPage = pg;

    QSet<QString> alive;
    for (const ImageItem& img : m_doc.images()) {
        if (img.animatedBytes.isEmpty())
            continue;
        alive.insert(img.id);
        auto it = m_animatedPlayers.find(img.id);
        if (it == m_animatedPlayers.end()) {
            AnimatedPlayer pl;
            pl.data = img.animatedBytes;
            pl.buffer = new QBuffer(this);
            pl.buffer->setData(pl.data);
            pl.buffer->open(QIODevice::ReadOnly);
            pl.movie = new QMovie(pl.buffer, QByteArray(), this);
            // CacheNone: decodificar cuadro a cuadro; CacheAll guarda todos los cuadros en RAM (GIF grandes = cientos de MB).
            pl.movie->setCacheMode(QMovie::CacheNone);
            const QString imgId = img.id;
            connect(pl.movie, &QMovie::frameChanged, this, [this, imgId](int) {
                for (const ImageItem& cur : m_doc.images()) {
                    if (cur.id == imgId) {
                        const Viewport& vp = m_doc.viewport();
                        const QRect sr = QRectF(cur.rect.left() * vp.zoom + vp.x,
                                                cur.rect.top() * vp.zoom + vp.y,
                                                cur.rect.width() * vp.zoom,
                                                cur.rect.height() * vp.zoom)
                                             .toAlignedRect()
                                             .adjusted(-6, -6, 6, 6);
                        if (sr.intersects(rect()))
                            update(sr.intersected(rect()));
                        break;
                    }
                }
            });
            pl.movie->start();
            if (img.animatedPaused || m_streamMode)
                pl.movie->setPaused(true);
            m_animatedPlayers.insert(img.id, pl);
        } else if (it->movie) {
            const bool wantPaused = img.animatedPaused || m_streamMode;
            if (wantPaused && it->movie->state() == QMovie::Running)
                it->movie->setPaused(true);
            else if (!wantPaused && it->movie->state() != QMovie::Running)
                it->movie->setPaused(false);
        }
    }

    for (auto it = m_animatedPlayers.begin(); it != m_animatedPlayers.end();) {
        if (!alive.contains(it.key())) {
            if (it->movie) {
                it->movie->stop();
                it->movie->deleteLater();
            }
            if (it->buffer)
                it->buffer->deleteLater();
            it = m_animatedPlayers.erase(it);
        } else {
            ++it;
        }
    }
}

QImage CanvasWidget::animatedFrameFor(const ImageItem& image) const {
    const auto it = m_animatedPlayers.constFind(image.id);
    if (it != m_animatedPlayers.constEnd() && it->movie) {
        const QImage cur = it->movie->currentImage();
        if (!cur.isNull())
            return cur;
    }
    return image.image;
}

void CanvasWidget::invalidateStaticCache() {
    m_zooming = m_pinching;
    m_staticCacheDirty = true;
    m_overview = {};
    update();
}

// La caché corresponde al lienzo visible tal cual, sin capas separadas ni restos de paneo.
bool CanvasWidget::staticCacheCurrent() const {
    const double dpr = devicePixelRatioF();
    const Viewport& vp = m_doc.viewport();
    return !m_staticCacheDirty && !m_staticCache.isNull()
        && m_staticCache.size() == QSize(qCeil(width() * dpr), qCeil(height() * dpr))
        && m_staticCache.devicePixelRatio() == dpr && m_hlBackground.isNull() && m_hlInk.isNull()
        && m_cacheViewport.x == vp.x && m_cacheViewport.y == vp.y && m_cacheViewport.zoom == vp.zoom;
}

void CanvasWidget::invalidateStaticRegion(const QRectF& world) {
    if (!staticCacheCurrent() || hasSelection()) {
        invalidateStaticCache();
        return;
    }
    const double dpr = devicePixelRatioF();
    const Viewport& vp = m_doc.viewport();
    const QPointF offset(vp.x, vp.y);
    const QRect phys = QRectF((world.topLeft() * vp.zoom + offset) * dpr,
                              (world.bottomRight() * vp.zoom + offset) * dpr)
                           .toAlignedRect()
                           .adjusted(-1, -1, 1, 1)
                           .intersected(m_staticCache.rect());
    if (phys.isEmpty())
        return;
    m_staticStaleRect = m_staticStaleRect.united(phys);
    update(QRectF(phys.left() / dpr, phys.top() / dpr, phys.width() / dpr, phys.height() / dpr)
               .toAlignedRect()
               .intersected(rect()));
}

void CanvasWidget::repaintStaleStaticRegion() {
    if (m_staticStaleRect.isEmpty())
        return;
    const double dpr = devicePixelRatioF();
    const QRectF logical(m_staticStaleRect.left() / dpr, m_staticStaleRect.top() / dpr,
                         m_staticStaleRect.width() / dpr, m_staticStaleRect.height() / dpr);
    m_staticStaleRect = {};
    QPainter p(&m_staticCache);
    paintStaticCacheRegion(p, logical, m_cacheViewport, dpr);
}

void CanvasWidget::paintStaticCacheRegion(QPainter& p,
                                          const QRectF& logicalRegion,
                                          const Viewport& vp,
                                          double dpr) {
    if (logicalRegion.isEmpty() || vp.zoom <= 0.0)
        return;

    const auto& strokes = m_doc.strokes();
    const auto& shapes = m_doc.shapes();
    const auto& images = m_doc.images();
    const auto& texts = m_doc.texts();
    const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
    const bool hasPdfPage = hasPdfBackground(images);
    const QRectF& pageSheet = m_doc.currentPage().notesSheetRect;
    const QRectF sheet = hasPdfPage ? QRectF()
        : (!pageSheet.isEmpty() ? pageSheet : sheetRectForPageFormat(m_doc.pageFormat()));
    const bool finiteSheet = hasPdfPage || !sheet.isEmpty();
    // En Hoja A4, Diapo 16:9 y PDFs, el exterior ("la mesa") tiene un tono de escritorio
    // diferenciado para que la hoja centrada destaque con claridad.
    const QColor deskColor = (m_uiDarkMode || theme.isDark) ? QColor("#0b0b0d") : QColor("#f2f2f6");

    p.save();
    p.setClipRect(logicalRegion);
    p.save();
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(logicalRegion, finiteSheet ? deskColor : theme.background);
    p.restore();

    p.translate(vp.x, vp.y);
    p.scale(vp.zoom, vp.zoom);
    const QRectF visible((logicalRegion.left() - vp.x) / vp.zoom,
                         (logicalRegion.top() - vp.y) / vp.zoom,
                         logicalRegion.width() / vp.zoom,
                         logicalRegion.height() / vp.zoom);
    const double padWorld = 6.0 / vp.zoom;
    const QRectF cullVisible = visible.adjusted(-padWorld, -padWorld, padWorld, padWorld);

    if (hasPdfPage) {
        // Modo presentación / PDF: fondo de escritorio limpio SIN cuadrícula de pizarra detrás.
    } else if (sheet.isEmpty()) {
        const auto& backdrop = m_doc.currentPage().backdrop;
        const bool hasBackdrop = backdrop && backdrop->isValid();
        const ThemeConfig pageTheme = hasBackdrop ? effectiveThemeConfig(theme.id, backdrop->solidColor) : theme;
        if (hasBackdrop)
            drawPageBackdrop(p, cullVisible, *backdrop);
        drawBackgroundTemplate(p, backgroundTemplate(), pageTheme, vp, cullVisible, templateScale());
    } else {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(sheet, theme.background);
        const auto& backdrop = m_doc.currentPage().backdrop;
        const bool hasBackdrop = backdrop && backdrop->isValid();
        if (hasBackdrop)
            drawPageBackdrop(p, sheet, *backdrop);
        const ThemeConfig gridTheme = hasBackdrop ? effectiveThemeConfig(theme.id, backdrop->solidColor) : theme;
        p.save();
        p.setClipRect(sheet, Qt::IntersectClip);
        drawBackgroundTemplate(p, backgroundTemplate(), gridTheme, vp,
                               sheet.intersected(cullVisible), templateScale(), sheet);
        p.restore();
        p.setBrush(Qt::NoBrush);
        QPen border(theme.isDark ? QColor(255, 255, 255, 38) : QColor(15, 23, 42, 36));
        border.setStyle(Qt::SolidLine);
        border.setWidthF(1.2 / vp.zoom);
        p.setPen(border);
        p.drawRect(sheet);
        p.restore();
        p.setClipRect(sheet, Qt::IntersectClip);
    }

    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto& pageLayers = m_doc.currentPage().layers;
    const bool singlePlainLayer = pageLayers.isEmpty()
        || (pageLayers.size() == 1 && pageLayers.first().visible && pageLayers.first().opacity >= 0.999);
    const bool lightBackdrop = m_doc.currentPage().backdrop
        && m_doc.currentPage().backdrop->isValid()
        && m_doc.currentPage().backdrop->solidColor.lightness() > 140;
    const bool lightHlBg = !theme.isDark || hasPdfPage || lightBackdrop;
    const QSet<QString> effectiveShapeIds = effectiveSelectedShapes(m_selectedShapeIds, m_selectedShapeId);
    auto isAttachedToSelected = [&](const ShapeItem& sh) {
        return shadeFollows(sh, effectiveShapeIds, shapes)
            || isRigidlyAttachedToSelected(sh, effectiveShapeIds);
    };
    if (singlePlainLayer) {
        for (int pass = 0; pass < 2; ++pass) {
            for (const auto& image : images) {
                if (image.isPdfPage != (pass == 0) || image.id == m_selectedImageId
                    || m_selectedImageIds.contains(image.id) || !image.animatedBytes.isEmpty()
                    || !image.rect.intersects(cullVisible))
                    continue;
                if (image.isPdfPage) {
                    p.fillRect(image.rect, Qt::white);
                }
                if (!image.isPdfPage) {
                    drawByStep(p, image.step, [&] { drawImageItem(p, image, image.image); });
                    continue;
                }
                p.save();
                p.setOpacity(p.opacity() * image.opacity);
                drawPdfPage(p, image, vp, dpr, cullVisible, !m_zooming);
                p.restore();
            }
        }
        auto drawPass = [&](QPainter& target, bool highlights) {
            for (const auto& stroke : strokes) {
                if ((stroke.tool == ToolType::Highlighter) != highlights
                    || m_selectedStrokeIds.contains(stroke.id)
                    || (m_hwTransition.active && m_hwTransition.hiddenStrokeIds.contains(stroke.id)))
                    continue;
                const double margin = std::max(16.0, stroke.size * 5.0);
                if (stroke.bounds.adjusted(-margin, -margin, margin, margin).intersects(cullVisible))
                    drawByStep(target, stroke.step, [&] { drawStroke(target, stroke, lightHlBg); });
            }
        };
        auto drawShapes = [&](QPainter& target, bool shading) {
            for (const auto& shape : shapes) {
                if ((shape.kind == ShapeKind::ShadedRegion) == shading && shape.id != m_selectedShapeId
                    && !m_selectedShapeIds.contains(shape.id) && !isAttachedToSelected(shape)
                    && (shape.bounds.isEmpty() || shape.bounds.intersects(cullVisible)))
                    drawByStep(target, shape.step, [&] { drawShape(target, shape); });
            }
        };

        drawShapes(p, true);
        if (m_hlDrawBehindInk) {
            drawPass(p, true);  // Highlights first
            drawShapes(p, false);
            drawPass(p, false); // Pens second
        } else {
            drawShapes(p, false);
            drawPass(p, false); // Pens first
            drawPass(p, true);  // Highlights second
        }
        for (const auto& item : texts) {
            if (item.id != m_selectedTextId && !m_selectedTextIds.contains(item.id)
                && !(m_hwTransition.active && m_hwTransition.hiddenTextIds.contains(item.id))
                && (item.bounds.isEmpty() || item.bounds.intersects(cullVisible)))
                drawByStep(p, item.step, [&] { drawRichTextItem(p, item, theme.isDark); });
        }
    } else {
        for (const auto& image : images) {
            if (!image.isPdfPage || image.id == m_selectedImageId
                || m_selectedImageIds.contains(image.id) || !image.rect.intersects(cullVisible))
                continue;
            p.fillRect(image.rect, Qt::white);
            p.save();
            p.setOpacity(p.opacity() * image.opacity);
            drawPdfPage(p, image, vp, dpr, cullVisible, !m_zooming);
            p.restore();
        }
        for (const auto& layer : pageLayers) {
            if (!layer.visible)
                continue;
            p.save();
            p.setOpacity(p.opacity() * std::clamp(layer.opacity, 0.05, 1.0));
            for (const auto& image : images) {
                if (image.isPdfPage || itemLayerKey(image.layerId) != layer.id
                    || image.id == m_selectedImageId || m_selectedImageIds.contains(image.id)
                    || !image.animatedBytes.isEmpty() || !image.rect.intersects(cullVisible))
                    continue;
                drawByStep(p, image.step, [&] { drawImageItem(p, image, image.image); });
            }
            auto drawLayerStrokes = [&](bool highlights) {
                for (const auto& stroke : strokes) {
                    if (itemLayerKey(stroke.layerId) != layer.id
                        || (stroke.tool == ToolType::Highlighter) != highlights
                        || m_selectedStrokeIds.contains(stroke.id)
                        || (m_hwTransition.active && m_hwTransition.hiddenStrokeIds.contains(stroke.id)))
                        continue;
                    const double margin = std::max(16.0, stroke.size * 5.0);
                    if (stroke.bounds.adjusted(-margin, -margin, margin, margin).intersects(cullVisible))
                        drawByStep(p, stroke.step, [&] { drawStroke(p, stroke, lightHlBg); });
                }
            };
            auto drawLayerShapes = [&](bool shading) {
                for (const auto& shape : shapes) {
                    if (itemLayerKey(shape.layerId) != layer.id
                        || (shape.kind == ShapeKind::ShadedRegion) != shading
                        || shape.id == m_selectedShapeId || m_selectedShapeIds.contains(shape.id)
                        || isAttachedToSelected(shape)
                        || !(shape.bounds.isEmpty() || shape.bounds.intersects(cullVisible)))
                        continue;
                    drawByStep(p, shape.step, [&] { drawShape(p, shape); });
                }
            };
            drawLayerShapes(true);
            if (m_hlDrawBehindInk) {
                drawLayerStrokes(true);
                drawLayerShapes(false);
                drawLayerStrokes(false);
            } else {
                drawLayerShapes(false);
                drawLayerStrokes(false);
                drawLayerStrokes(true);
            }
            for (const auto& item : texts) {
                if (itemLayerKey(item.layerId) != layer.id
                    || item.id == m_selectedTextId || m_selectedTextIds.contains(item.id)
                    || (m_hwTransition.active && m_hwTransition.hiddenTextIds.contains(item.id))
                    || !(item.bounds.isEmpty() || item.bounds.intersects(cullVisible)))
                    continue;
                drawByStep(p, item.step, [&] { drawRichTextItem(p, item, theme.isDark); });
            }
            p.restore();
        }
    }
    for (const auto& na : m_doc.noteAnchors()) {
        if (na.rect.intersects(cullVisible) || noteAnchorBadgeRect(na).intersects(cullVisible))
            drawNoteAnchor(p, na, false);
    }
    p.restore();
}

// Al cambiar el zoom todos los trazos necesitan contorno nuevo. Si eso no cabe en un cuadro, mientras
// se mueven los dedos se estira lo que ya estaba dibujado, y al parar se dibuja nítido.
bool CanvasWidget::canStretchCache() const {
    constexpr double kFrameBudgetMs = 6.0;
    if (!m_zooming || (!m_pinching && !tabletUi() && !m_streamMode && m_staticRebuildMs < kFrameBudgetMs) || m_staticCacheDirty || m_staticCache.isNull()
        || !m_hlBackground.isNull() || m_cacheViewport.zoom <= 0.0
        || m_staticCache.size() != QSize(qCeil(width() * devicePixelRatioF()), qCeil(height() * devicePixelRatioF())))
        return false;
    const double stretch = m_doc.viewport().zoom / m_cacheViewport.zoom;
    if (m_pinching && tabletUi())
        return stretch <= 4.0; // lo que falte alrededor lo pone la vista de lejos
    const double minStretch = m_pinching ? 0.25 : (m_streamMode ? 0.45 : (tabletUi() ? 0.60 : 0.8));
    const double maxStretch = m_pinching ? 4.0 : (m_streamMode ? 2.20 : (tabletUi() ? 1.75 : 1.5));
    if (stretch < minStretch || stretch > maxStretch)
        return false;
    // Si ya falta mucho por los lados, sale a cuenta dibujarlo entero.
    const QRectF seen = stretchedCacheRect().intersected(QRectF(rect()));
    const double minArea = m_pinching ? 0.04 : (m_streamMode ? 0.45 : 0.6);
    return seen.width() * seen.height() > minArea * width() * height();
}

QRectF CanvasWidget::stretchedCacheRect() const {
    const Viewport& vp = m_doc.viewport();
    const double stretch = vp.zoom / m_cacheViewport.zoom;
    return {vp.x - m_cacheViewport.x * stretch, vp.y - m_cacheViewport.y * stretch,
            m_staticCache.width() / m_staticCache.devicePixelRatio() * stretch,
            m_staticCache.height() / m_staticCache.devicePixelRatio() * stretch};
}

void CanvasWidget::seedOverview() {
    const QRectF sheet = activeFiniteSheetRect();
    if (!tabletUi() || sheet.isEmpty() || hasSelection() || !staticCacheCurrent() || !m_staticStaleRect.isEmpty()
        || !visibleWorldRect().contains(sheet))
        return;
    m_overview = {m_staticCache, m_cacheViewport, m_doc.revision(), m_doc.currentPageIndex()};
}

void CanvasWidget::ensureOverview() {
    const double dpr = devicePixelRatioF();
    const QSize pixels(qCeil(width() * dpr), qCeil(height() * dpr));
    const QRectF sheet = activeFiniteSheetRect();
    const QRectF seen = visibleWorldRect();
    const auto world = [this](const Viewport& vp) {
        return QRectF(-vp.x / vp.zoom, -vp.y / vp.zoom, width() / vp.zoom, height() / vp.zoom);
    };
    if (m_overview.image.size() == pixels && m_overview.image.devicePixelRatio() == dpr
        && m_overview.revision == m_doc.revision() && m_overview.page == m_doc.currentPageIndex()
        && world(m_overview.vp).adjusted(-0.5, -0.5, 0.5, 0.5).contains(sheet.isEmpty() ? seen : sheet))
        return;
    // De una hoja, entera; de la pizarra, tres veces lo que se ve, para no rehacerla a cada paso.
    const double zoom = sheet.isEmpty() ? m_doc.viewport().zoom / 3.0 : minZoom();
    const QPointF center = sheet.isEmpty() ? seen.center() : sheet.center();
    const Viewport vp{width() / 2.0 - center.x() * zoom, height() / 2.0 - center.y() * zoom, zoom};
    prepareVisibleInk(vp);
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(dpr);
    QPainter p(&image);
    paintStaticCacheRegion(p, QRectF(rect()), vp, dpr);
    p.end();
    m_overview = {image, vp, m_doc.revision(), m_doc.currentPageIndex()};
    ++m_overviewBuilds;
}

void CanvasWidget::paintStretchedCache(QPainter& p) {
    const QRectF target = stretchedCacheRect();
    // Cubrir hasta el último píxel entero, sin dejar huecos en los bordes.
    const QRect covered = QRect(QPoint(qCeil(target.left()), qCeil(target.top())),
                                QPoint(qFloor(target.right()) - 1, qFloor(target.bottom()) - 1))
                              .intersected(rect());
    if (m_pinching && tabletUi() && covered != rect()) {
        ensureOverview();
        const Viewport& vp = m_doc.viewport();
        const double k = vp.zoom / m_overview.vp.zoom;
        const auto theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
        const bool finite = !activeFiniteSheetRect().isEmpty() || !m_doc.currentPage().notesSheetRect.isEmpty();
        p.save();
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.fillRect(rect(), !finite ? theme.background
                                   : m_uiDarkMode || theme.isDark ? QColor("#0b0b0d") : QColor("#f2f2f6"));
        p.drawImage(QRectF(vp.x - m_overview.vp.x * k, vp.y - m_overview.vp.y * k, width() * k, height() * k),
                    m_overview.image, QRectF(m_overview.image.rect()));
        // Ya casi a ese tamaño se ve igual de bien, y encoger lo de cerca dejaría la letra a saltos.
        if (k > 1.5 && !covered.isEmpty()) {
            p.setClipRect(covered);
            p.drawImage(target, m_staticCache, QRectF(m_staticCache.rect()));
        }
        p.restore();
        return;
    }
    p.save();
    p.setClipRect(covered);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.setRenderHint(QPainter::SmoothPixmapTransform, !m_pinching);
    p.drawImage(target, m_staticCache, QRectF(m_staticCache.rect()));
    p.restore();
    if (covered == rect())
        return;
    const QRegion exposed = QRegion(rect()) - covered;
    if (m_pinching) {
        // El coste de recorrer de nuevo todos los trazos por cada franja es prohibitivo.
        const auto theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
        const bool finite = !activeFiniteSheetRect().isEmpty() || !m_doc.currentPage().notesSheetRect.isEmpty();
        const QColor desk = m_uiDarkMode || theme.isDark ? QColor("#0b0b0d") : QColor("#f2f2f6");
        for (const QRect& strip : exposed)
            p.fillRect(strip, finite ? desk : theme.background);
        return;
    }
    for (const QRect& strip : exposed)
        paintStaticCacheRegion(p, strip, m_doc.viewport(), devicePixelRatioF());
}

bool CanvasWidget::scrollStaticCacheToViewport() {
    const double dpr = devicePixelRatioF();
    const QSize pixels(qCeil(width() * dpr), qCeil(height() * dpr));
    const Viewport& vp = m_doc.viewport();
    if (pixels.isEmpty() || vp.zoom <= 0.0 || m_staticCacheDirty || m_staticCache.isNull()
        || m_staticCache.size() != pixels || m_staticCache.devicePixelRatio() != dpr
        || m_staticCache.format() != QImage::Format_ARGB32_Premultiplied
        || m_cacheViewport.zoom <= 0.0 || std::abs(vp.zoom - m_cacheViewport.zoom) >= 1e-9
        || !m_hlBackground.isNull() || !m_hlInk.isNull()
        || m_hasActiveStroke || m_hasActiveShape) {
        return false;
    }

    repaintStaleStaticRegion();
    const int physDx = qRound((vp.x - m_cacheViewport.x) * dpr);
    const int physDy = qRound((vp.y - m_cacheViewport.y) * dpr);
    if (physDx == 0 && physDy == 0)
        return true;
    if (std::abs(physDx) >= pixels.width() || std::abs(physDy) >= pixels.height())
        return false;

    const QRect physFull(QPoint(0, 0), pixels);
    const QRect physDest = physFull.translated(physDx, physDy).intersected(physFull);
    const QRect physSrc = physDest.translated(-physDx, -physDy);
    constexpr int kBytesPerPixel = 4;
    const size_t rowBytes = size_t(physDest.width()) * kBytesPerPixel;
    if (physDy > 0) {
        for (int row = physDest.height() - 1; row >= 0; --row) {
            const uchar* srcLine = m_staticCache.constScanLine(physSrc.top() + row)
                + physSrc.left() * kBytesPerPixel;
            uchar* dstLine = m_staticCache.scanLine(physDest.top() + row)
                + physDest.left() * kBytesPerPixel;
            std::memmove(dstLine, srcLine, rowBytes);
        }
    } else {
        for (int row = 0; row < physDest.height(); ++row) {
            const uchar* srcLine = m_staticCache.constScanLine(physSrc.top() + row)
                + physSrc.left() * kBytesPerPixel;
            uchar* dstLine = m_staticCache.scanLine(physDest.top() + row)
                + physDest.left() * kBytesPerPixel;
            std::memmove(dstLine, srcLine, rowBytes);
        }
    }

    Viewport shiftedVp = m_cacheViewport;
    shiftedVp.x += double(physDx) / dpr;
    shiftedVp.y += double(physDy) / dpr;
    m_cacheViewport = shiftedVp;

    QRegion physExposed(physFull);
    physExposed -= physDest;
    QPainter p(&m_staticCache);
    for (const QRect& physStrip : physExposed) {
        const QRectF logicalStrip(physStrip.left() / dpr,
                                  physStrip.top() / dpr,
                                  physStrip.width() / dpr,
                                  physStrip.height() / dpr);
        paintStaticCacheRegion(p, logicalStrip, shiftedVp, dpr);
    }
    return true;
}

// Tras unos segundos de calma: fuera la reserva del paneo y los contornos de otras páginas (se
// rehacen al volver), y lo que el asignador guarda libre vuelve al sistema.
void CanvasWidget::releaseIdleMemory() {
    if (m_mode != InteractionMode::None || m_tabletTipDown) {
        m_idleMemoryTimer->start();
        return;
    }
    m_staticCacheScratch = QImage();
    if (!m_pinching)
        m_overview = {};
    if (!m_hasActiveStroke) {
        m_liveInk.reset(m_liveInkLayer);
        m_liveInkLayer = QImage();
        if (!hasSelection()) {
            m_hlBackground = QImage();
            m_hlInk = QImage();
        }
    }
    for (int i = 0; i < m_doc.pageCount(); ++i)
        if (i != m_doc.currentPageIndex())
            for (const Stroke& stroke : m_doc.page(i).strokes)
                dropStrokePathCache(stroke);
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

// Al cambiar de zoom o de página casi todos los trazos necesitan contorno nuevo a la vez.
void CanvasWidget::prepareVisibleInk(const Viewport& vp) {
    const int detail = strokeDetailBucket(vp.zoom);
    if (vp.zoom <= 0.0 || (detail == m_preparedInkDetail && m_doc.currentPageIndex() == m_preparedInkPage))
        return;
    m_preparedInkDetail = detail;
    m_preparedInkPage = m_doc.currentPageIndex();
    const double pad = 6.0 / vp.zoom;
    const QRectF visible = QRectF(-vp.x / vp.zoom, -vp.y / vp.zoom, width() / vp.zoom, height() / vp.zoom)
                               .adjusted(-pad, -pad, pad, pad);
    QVector<const Stroke*> ink;
    for (const Stroke& stroke : std::as_const(m_doc).strokes()) {
        const double margin = std::max(16.0, stroke.size * 5.0);
        if (stroke.bounds.adjusted(-margin, -margin, margin, margin).intersects(visible))
            ink.append(&stroke);
    }
    prepareStrokePaths(ink, vp.zoom);
}

void CanvasWidget::rebuildStaticCache() {
    const double dpr = devicePixelRatioF();
    const QSize pixels(qCeil(width() * dpr), qCeil(height() * dpr));
    if (pixels.isEmpty())
        return;
    m_staticStaleRect = {};
    ++m_staticRebuilds;
    QElapsedTimer clock;
    clock.start();
    const auto timed = qScopeGuard([&] { m_staticRebuildMs = double(clock.nsecsElapsed()) / 1e6; });
    prepareVisibleInk(m_doc.viewport());
    m_idleMemoryTimer->start();
    if (m_staticCache.size() != pixels || m_staticCache.devicePixelRatio() != dpr) {
        m_staticCache = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
        m_staticCache.setDevicePixelRatio(dpr);
    }

    const Viewport& vp = m_doc.viewport();
    const auto& strokes = m_doc.strokes();
    const auto& shapes = m_doc.shapes();
    const auto& images = m_doc.images();
    const auto& texts = m_doc.texts();
    const bool selectedHighlight = hasSelectedHighlightStroke(strokes, m_selectedStrokeIds);
    const bool selectedShade = hasSelectedShadedRegion(shapes, m_selectedShapeIds, m_selectedShapeId);
    const bool imageUnderlay = !m_selectedImageId.isEmpty() || !m_selectedImageIds.isEmpty();
    const bool splitHighlightLayers =
        (m_hasActiveStroke && m_activeStroke.tool == ToolType::Highlighter && m_hlDrawBehindInk)
        || selectedHighlight || selectedShade || imageUnderlay;

    if (!splitHighlightLayers) {
        QPainter p(&m_staticCache);
        paintStaticCacheRegion(p, QRectF(rect()), vp, dpr);
        m_hlBackground = QImage();
        m_hlInk = QImage();
        m_cacheViewport = vp;
        m_staticCacheDirty = false;
        return;
    }

    const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
    const bool hasPdfPage = hasPdfBackground(images);
    const QRectF& pageSheet = m_doc.currentPage().notesSheetRect;
    const QRectF sheet = hasPdfPage ? QRectF()
        : (!pageSheet.isEmpty() ? pageSheet : sheetRectForPageFormat(m_doc.pageFormat()));
    const bool finiteSheet = hasPdfPage || !sheet.isEmpty();
    const QColor deskColor = (m_uiDarkMode || theme.isDark) ? QColor("#0b0b0d") : QColor("#f2f2f6");
    m_staticCache.fill(finiteSheet ? deskColor : theme.background);

    QPainter p(&m_staticCache);
    p.translate(vp.x, vp.y);
    p.scale(vp.zoom, vp.zoom);
    const QRectF visible(screenToWorld(QPointF(0, 0)), screenToWorld(QPointF(width(), height())));
    if (hasPdfPage) {
        // Modo presentación / PDF: fondo de escritorio limpio SIN cuadrícula de pizarra detrás.
    } else if (sheet.isEmpty()) {
        const auto& backdrop = m_doc.currentPage().backdrop;
        const bool hasBackdrop = backdrop && backdrop->isValid();
        const ThemeConfig pageTheme = hasBackdrop ? effectiveThemeConfig(theme.id, backdrop->solidColor) : theme;
        if (hasBackdrop)
            drawPageBackdrop(p, visible, *backdrop);
        drawBackgroundTemplate(p, backgroundTemplate(), pageTheme, vp, visible, templateScale());
    } else {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(sheet, theme.background);
        const auto& backdrop = m_doc.currentPage().backdrop;
        const bool hasBackdrop = backdrop && backdrop->isValid();
        if (hasBackdrop)
            drawPageBackdrop(p, sheet, *backdrop);
        const ThemeConfig gridTheme = hasBackdrop ? effectiveThemeConfig(theme.id, backdrop->solidColor) : theme;
        p.save();
        p.setClipRect(sheet, Qt::IntersectClip);
        drawBackgroundTemplate(p, backgroundTemplate(), gridTheme, vp, sheet.intersected(visible),
                               templateScale(), sheet);
        p.restore();
        p.setBrush(Qt::NoBrush);
        QPen border(theme.isDark ? QColor(255, 255, 255, 38) : QColor(15, 23, 42, 36));
        border.setStyle(Qt::SolidLine);
        border.setWidthF(1.2 / vp.zoom);
        p.setPen(border);
        p.drawRect(sheet);
        p.restore();
        p.setClipRect(sheet, Qt::IntersectClip);
    }

    p.setRenderHint(QPainter::SmoothPixmapTransform);
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto& image : images) {
            if (image.isPdfPage != (pass == 0) || image.id == m_selectedImageId
                || m_selectedImageIds.contains(image.id) || !image.animatedBytes.isEmpty()
                || (!image.isPdfPage && !isLayerVisible(image.layerId))
                || !image.rect.intersects(visible))
                continue;
            if (image.isPdfPage) {
                p.fillRect(image.rect, Qt::white);
            }
            if (!image.isPdfPage) {
                p.save();
                p.setOpacity(p.opacity() * layerOpacity(image.layerId));
                drawByStep(p, image.step, [&] { drawImageItem(p, image, image.image); });
                p.restore();
                continue;
            }
            p.save();
            p.setOpacity(p.opacity() * image.opacity);
            drawPdfPage(p, image, vp, dpr, visible, !m_zooming);
            p.restore();
        }
    }

    const bool lightBackdrop = m_doc.currentPage().backdrop
        && m_doc.currentPage().backdrop->isValid()
        && m_doc.currentPage().backdrop->solidColor.lightness() > 140;
    const bool lightHlBg = !theme.isDark || hasPdfPage || lightBackdrop;
    auto drawPass = [&](QPainter& target, bool highlights) {
        for (const auto& stroke : strokes) {
            if ((stroke.tool == ToolType::Highlighter) != highlights
                || m_selectedStrokeIds.contains(stroke.id)
                || !isLayerVisible(stroke.layerId)
                || (m_hwTransition.active && m_hwTransition.hiddenStrokeIds.contains(stroke.id)))
                continue;
            const double margin = std::max(16.0, stroke.size * 5.0);
            if (stroke.bounds.adjusted(-margin, -margin, margin, margin).intersects(visible)) {
                target.save();
                target.setOpacity(target.opacity() * layerOpacity(stroke.layerId));
                drawByStep(target, stroke.step, [&] { drawStroke(target, stroke, lightHlBg); });
                target.restore();
            }
        }
    };
    const QSet<QString> effectiveShapeIds = effectiveSelectedShapes(m_selectedShapeIds, m_selectedShapeId);
    auto isAttachedToSelected = [&](const ShapeItem& sh) {
        return shadeFollows(sh, effectiveShapeIds, shapes)
            || isRigidlyAttachedToSelected(sh, effectiveShapeIds);
    };
    auto drawShapes = [&](QPainter& target, bool shading) {
        for (const auto& shape : shapes) {
            if ((shape.kind == ShapeKind::ShadedRegion) == shading && shape.id != m_selectedShapeId
                && !m_selectedShapeIds.contains(shape.id) && !isAttachedToSelected(shape)
                && isLayerVisible(shape.layerId)
                && (shape.bounds.isEmpty() || shape.bounds.intersects(visible))) {
                target.save();
                target.setOpacity(target.opacity() * layerOpacity(shape.layerId));
                drawByStep(target, shape.step, [&] { drawShape(target, shape); });
                target.restore();
            }
        }
    };

    if (!imageUnderlay)
        drawShapes(p, true);
    if (!imageUnderlay && !selectedShade)
        drawPass(p, true);
    m_hlBackground = m_staticCache.copy();
    if (m_hlInk.size() != pixels || m_hlInk.devicePixelRatio() != dpr) {
        m_hlInk = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
        m_hlInk.setDevicePixelRatio(dpr);
    }
    m_hlInk.fill(Qt::transparent);
    {
        QPainter inkPainter(&m_hlInk);
        inkPainter.translate(vp.x, vp.y);
        inkPainter.scale(vp.zoom, vp.zoom);
        if (!sheet.isEmpty())
            inkPainter.setClipRect(sheet, Qt::IntersectClip);
        if (imageUnderlay)
            drawShapes(inkPainter, true);
        if (imageUnderlay || selectedShade)
            drawPass(inkPainter, true);
        drawShapes(inkPainter, false);
        drawPass(inkPainter, false);
        for (const auto& item : texts) {
            if (item.id != m_selectedTextId && !m_selectedTextIds.contains(item.id)
                && isLayerVisible(item.layerId)
                && !(m_hwTransition.active && m_hwTransition.hiddenTextIds.contains(item.id))
                && (item.bounds.isEmpty() || item.bounds.intersects(visible))) {
                inkPainter.save();
                inkPainter.setOpacity(inkPainter.opacity() * layerOpacity(item.layerId));
                drawByStep(inkPainter, item.step, [&] { drawRichTextItem(inkPainter, item, theme.isDark); });
                inkPainter.restore();
            }
        }
        for (const auto& na : m_doc.noteAnchors()) {
            if (na.rect.intersects(visible) || noteAnchorBadgeRect(na).intersects(visible))
                drawNoteAnchor(inkPainter, na, false);
        }
    }
    p.save();
    p.resetTransform();
    p.drawImage(QPointF(0, 0), m_hlInk);
    p.restore();
    m_cacheViewport = vp;
    m_staticCacheDirty = false;
}

bool CanvasWidget::appendStrokeToStaticCache(const Stroke& stroke) {
    const Viewport& vp = m_doc.viewport();
    const double dpr = devicePixelRatioF();
    const QSize pixels(qCeil(width() * dpr), qCeil(height() * dpr));
    const auto& pageLayers = m_doc.currentPage().layers;
    const bool singlePlainLayer = pageLayers.isEmpty()
        || (pageLayers.size() == 1 && pageLayers.first().visible && pageLayers.first().opacity >= 0.999);
    const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
    const bool hasPdfPage = hasPdfBackground(m_doc.images());
    const QRectF& pageSheet = m_doc.currentPage().notesSheetRect;
    const QRectF sheet = hasPdfPage ? QRectF()
        : (!pageSheet.isEmpty() ? pageSheet : sheetRectForPageFormat(m_doc.pageFormat()));
    const bool lightBackdrop = m_doc.currentPage().backdrop
        && m_doc.currentPage().backdrop->isValid()
        && m_doc.currentPage().backdrop->solidColor.lightness() > 140;
    const bool lightHlBg = !theme.isDark || hasPdfPage || lightBackdrop;
    const double margin = std::max(16.0, stroke.size * 5.0);
    const QRectF wb = stroke.bounds.adjusted(-margin, -margin, margin, margin);
    const QPointF offset(vp.x, vp.y);
    QRect dirty = QRectF(wb.topLeft() * vp.zoom + offset, wb.bottomRight() * vp.zoom + offset)
                      .adjusted(-4.0, -4.0, 4.0, 4.0)
                      .toAlignedRect()
                      .intersected(rect());
    if (!m_lastLiveDirtyRect.isEmpty())
        dirty = dirty.isEmpty() ? m_lastLiveDirtyRect : dirty.united(m_lastLiveDirtyRect);

    // Resaltador detrás de la tinta: si m_hlBackground/m_hlInk siguen vigentes, pintarlo
    // directo sobre m_hlBackground y recomponer solo el área sucia en m_staticCache.
    if (stroke.tool == ToolType::Highlighter && m_hlDrawBehindInk) {
        if (m_staticCacheDirty || hasSelection() || !singlePlainLayer
            || m_staticCache.isNull() || m_hlBackground.isNull() || m_hlInk.isNull()
            || m_staticCache.size() != pixels || m_hlBackground.size() != pixels || m_hlInk.size() != pixels
            || m_staticCache.devicePixelRatio() != dpr || m_hlBackground.devicePixelRatio() != dpr
            || m_hlInk.devicePixelRatio() != dpr
            || m_cacheViewport.x != vp.x || m_cacheViewport.y != vp.y || m_cacheViewport.zoom != vp.zoom) {
            return false;
        }
        repaintStaleStaticRegion();
        {
            QPainter bg(&m_hlBackground);
            bg.translate(vp.x, vp.y);
            bg.scale(vp.zoom, vp.zoom);
            if (!sheet.isEmpty())
                bg.setClipRect(sheet, Qt::IntersectClip);
            drawStroke(bg, stroke, lightHlBg);
        }
        if (!dirty.isEmpty()) {
            QPainter dst(&m_staticCache);
            blitImageRegion(dst, m_hlBackground, dirty, dpr, /*opaque=*/true);
            blitImageRegion(dst, m_hlInk, dirty, dpr, /*opaque=*/false);
            update(dirty);
        }
        return true;
    }

    const bool canAppend = (stroke.tool == ToolType::Pen || stroke.tool == ToolType::Ballpoint
                            || (stroke.tool == ToolType::Highlighter && !m_hlDrawBehindInk));
    if (!canAppend || hasSelection() || !staticCacheCurrent())
        return false;
    // Lo que va por encima de la tinta (textos, apuntes, resaltador delante) o varias capas
    // obliga a repintar el trozo en su orden exacto; si no, basta con añadir el trazo encima.
    const bool underSomething = !singlePlainLayer
        || std::any_of(m_doc.texts().cbegin(), m_doc.texts().cend(),
                       [&](const TextItem& t) { return t.bounds.isEmpty() || t.bounds.intersects(wb); })
        || std::any_of(m_doc.noteAnchors().cbegin(), m_doc.noteAnchors().cend(),
                       [&](const NoteAnchor& na) {
                           return na.rect.intersects(wb) || noteAnchorBadgeRect(na).intersects(wb);
                       })
        || (!m_hlDrawBehindInk && stroke.tool != ToolType::Highlighter
            && std::any_of(m_doc.strokes().cbegin(), m_doc.strokes().cend(), [&](const Stroke& s) {
                   return s.tool == ToolType::Highlighter && s.bounds.intersects(wb);
               }));
    if (underSomething) {
        if (!m_lastLiveDirtyRect.isEmpty())
            update(m_lastLiveDirtyRect);
        invalidateStaticRegion(wb);
        return true;
    }
    repaintStaleStaticRegion();
    {
        QPainter p(&m_staticCache);
        p.translate(vp.x, vp.y);
        p.scale(vp.zoom, vp.zoom);
        if (!sheet.isEmpty())
            p.setClipRect(sheet, Qt::IntersectClip);
        drawStroke(p, stroke, lightHlBg);
    }

    if (!dirty.isEmpty())
        update(dirty);
    return true;
}

void CanvasWidget::inkTraceBegin() {
    m_inkTrace = std::make_unique<InkTrace>();
}

void CanvasWidget::inkTraceEvent(qint64 eventMs) {
    auto& t = *m_inkTrace;
    if (t.lastEventMs > 0)
        t.eventGapMs.append(double(eventMs - t.lastEventMs));
    t.lastEventMs = eventMs;
    t.newestUnpaintedEventMs = eventMs;
    ++t.events;
}

void CanvasWidget::inkTracePaintBegin() {
    auto& t = *m_inkTrace;
    const qint64 now = nowMs();
    if (t.lastPaintStartMs > 0)
        t.paintGapMs.append(double(now - t.lastPaintStartMs));
    t.lastPaintStartMs = now;
    t.paintTimer.start();
}

void CanvasWidget::inkTracePaintEnd() {
    auto& t = *m_inkTrace;
    t.paintCostMs.append(double(t.paintTimer.nsecsElapsed()) / 1.0e6);
    if (t.newestUnpaintedEventMs > 0) {
        t.latencyMs.append(double(nowMs() - t.newestUnpaintedEventMs));
        if (m_gpuSurface)
            t.pendingSwapEventMs = t.newestUnpaintedEventMs;
        t.newestUnpaintedEventMs = 0;
    }
    ++t.paints;
}

void CanvasWidget::inkTraceEnd() {
    if (!m_inkTrace)
        return;
    const auto& t = *m_inkTrace;
    qInfo().noquote() << "[ink-trace] stroke:" << t.events << "events," << t.paints << "paints |"
                      << traceStats("event-gap-ms", t.eventGapMs) << "|"
                      << traceStats("paint-gap-ms", t.paintGapMs) << "|"
                      << traceStats("paint-cost-ms", t.paintCostMs) << "|"
                      << traceStats("event-to-paint-end-ms", t.latencyMs)
                      << "| pacing:" << (m_inkFramePacing ? "frame" : "immediate")
                      << "| backend:" << renderBackendName();
    if (m_gpuSurface)
        qInfo().noquote() << "[ink-trace] gpu:" << traceStats("upload-ms", t.uploadMs) << "|"
                          << traceStats("event-to-swap-ms", t.swapLatencyMs);
    m_inkTrace.reset();
}

// Ritmo de cuadros del trazo. "immediate" (por defecto) = update() por evento: Qt agrupa los
// update() en un UpdateRequest de baja prioridad que se procesa tras vaciar los eventos de
// entrada pendientes, es decir, ya pinta una vez por lote de eventos con el dato mas reciente.
// "frame" (FINILY_INK_PACING=frame) limita ademas a ~1 paint por periodo de refresco.
void CanvasWidget::requestInkUpdate(const QRect& dirty) {
    if (!m_inkFramePacing && !m_streamMode && !m_zooming) {
        update(dirty);
        return;
    }
    m_inkPendingDirty = m_inkPendingDirty.isEmpty() ? dirty : m_inkPendingDirty.united(dirty);
    const QScreen* scr = screen();
    const double rawHz = (scr && scr->refreshRate() > 20.0) ? scr->refreshRate() : 60.0;
    const double hz = m_streamMode ? std::min(rawHz, 60.0) : rawHz;
    const qint64 periodUs = qint64(1.0e6 / hz);
    const qint64 sinceUs = steadyUs() - m_inkLastPaintStartUs;
    // Pinta ya si el ultimo paint fue hace casi un cuadro; si no, difiere el resto.
    const qint64 waitUs = periodUs * 9 / 10 - sinceUs;
    if (waitUs <= 500) {
        update(m_inkPendingDirty);
        m_inkPendingDirty = {};
        if (m_inkPacingTimer)
            m_inkPacingTimer->stop();
        return;
    }
    if (!m_inkPacingTimer) {
        m_inkPacingTimer = new QTimer(this);
        m_inkPacingTimer->setSingleShot(true);
        m_inkPacingTimer->setTimerType(Qt::PreciseTimer);
        connect(m_inkPacingTimer, &QTimer::timeout, this, [this] {
            if (!m_inkPendingDirty.isEmpty())
                update(m_inkPendingDirty);
            m_inkPendingDirty = {};
        });
    }
    if (!m_inkPacingTimer->isActive())
        m_inkPacingTimer->start(int(std::max<qint64>(1, waitUs / 1000)));
}

void CanvasWidget::cancelPendingInkPacing() {
    m_inkPendingDirty = {};
    if (m_inkPacingTimer)
        m_inkPacingTimer->stop();
}

struct CanvasWidget::PaintTraceScope {
    CanvasWidget* w;
    explicit PaintTraceScope(CanvasWidget* widget) : w(widget) {
        w->m_inkLastPaintStartUs = steadyUs();
        if (w->m_inkTrace)
            w->inkTracePaintBegin();
    }
    ~PaintTraceScope() {
        if (w->m_inkTrace)
            w->inkTracePaintEnd();
    }
};

QString CanvasWidget::renderBackendName() const {
    return m_gpuSurface ? QStringLiteral("gpu") : QStringLiteral("raster");
}

void CanvasWidget::update() {
#if FINILY_HAS_GPU_CANVAS
    if (m_gpuSurface) {
        m_gpuSurface->requestRepaint(QRegion(rect()));
        return;
    }
#endif
    QWidget::update();
}

void CanvasWidget::update(const QRect& r) {
#if FINILY_HAS_GPU_CANVAS
    if (m_gpuSurface) {
        m_gpuSurface->requestRepaint(QRegion(r));
        return;
    }
#endif
    QWidget::update(r);
}

void CanvasWidget::update(const QRegion& r) {
#if FINILY_HAS_GPU_CANVAS
    if (m_gpuSurface) {
        m_gpuSurface->requestRepaint(r);
        return;
    }
#endif
    QWidget::update(r);
}

void CanvasWidget::setupGpuCanvas() {
#if FINILY_HAS_GPU_CANVAS
    if (!gpuCanvasRequested())
        return; // flag apagado: no se instancia nada OpenGL
    QString why;
    if (!gpuCanvasAvailable(&why)) {
        qWarning().noquote() << "[gpu-canvas] lienzo GPU pedido pero OpenGL no está disponible ("
                             << why << "); se usa el lienzo raster";
        return;
    }
    m_gpuSurface = new GpuCanvasSurface(
        [this](QPainter& p, const QRect& dirty) {
            PaintTraceScope trace(this);
            composeFrame(p, dirty);
            if (m_magnifierWatching || m_audienceWatching)
                emit contentRepainted();
        },
        this);
    m_gpuSurface->setGeometry(rect());
    m_gpuSurface->lower(); // el editor de texto en línea y demás hijos quedan encima
    connect(m_gpuSurface, &GpuCanvasSurface::failed, this, &CanvasWidget::fallbackToRaster);
    connect(m_gpuSurface, &QOpenGLWidget::frameSwapped, this, [this] {
        if (!m_inkTrace || !m_gpuSurface)
            return;
        auto& t = *m_inkTrace;
        t.uploadMs.append(m_gpuSurface->lastUploadMs());
        if (t.pendingSwapEventMs > 0) {
            t.swapLatencyMs.append(double(nowMs() - t.pendingSwapEventMs));
            t.pendingSwapEventMs = 0;
        }
    });
#endif
}

void CanvasWidget::fallbackToRaster(const QString& reason) {
#if FINILY_HAS_GPU_CANVAS
    if (!m_gpuSurface)
        return;
    qWarning().noquote() << "[gpu-canvas] fallo del lienzo GPU (" << reason
                         << "); se vuelve al lienzo raster";
    GpuCanvasSurface* surface = m_gpuSurface;
    m_gpuSurface = nullptr;
    surface->hide();
    surface->deleteLater();
    QWidget::update();
#else
    Q_UNUSED(reason);
#endif
}

// Renderizar en vivo al hacer zoom evita recortes ("texturas cargando"), borrosidad
// temporal y desapariciones de figuras seleccionadas; los PDF ya usan cachedOverview al vuelo.
void CanvasWidget::paintEvent(QPaintEvent* event) {
#if FINILY_HAS_GPU_CANVAS
    if (m_gpuSurface) {
        // La superficie GL (hijo opaco) cubre el lienzo: solo se le reenvía el área.
        m_gpuSurface->requestRepaint(event->region());
        return;
    }
#endif
    PaintTraceScope paintTraceScope(this);
    const QRect dirty = event->rect().intersected(rect());
    if (dirty.isEmpty())
        return;
    QPainter p(this);
    composeFrame(p, dirty);
    if (m_magnifierWatching || m_audienceWatching)
        emit contentRepainted();
}

// Zona de pantalla que ocupa la selección desplazada `delta`, con marco y tiradores. Vacía si no se
// puede acotar (los rótulos de las figuras pueden caer fuera de su marco).
QRect CanvasWidget::movingSelectionRect(const QPointF& delta) const {
    if (!m_selectedShapeIds.isEmpty() || m_lassoBounds.isEmpty())
        return {};
    double margin = 48.0 / m_doc.viewport().zoom;
    for (const auto& stroke : m_doc.strokes())
        if (m_selectedStrokeIds.contains(stroke.id))
            margin = std::max(margin, std::max(16.0, stroke.size * 5.0));
    for (const auto& image : m_doc.images()) // girada, asoma por fuera de su rectángulo
        if (m_selectedImageIds.contains(image.id) && std::abs(image.rotationDeg) > 1e-3)
            margin = std::max(margin, std::max(image.rect.width(), image.rect.height()));
    const Viewport& vp = m_doc.viewport();
    const QPointF offset(vp.x, vp.y);
    const QRectF r = m_lassoBounds.translated(delta).adjusted(-margin, -margin, margin, margin);
    return QRectF(r.topLeft() * vp.zoom + offset, r.bottomRight() * vp.zoom + offset)
        .toAlignedRect()
        .intersected(rect());
}

// Con algo bloqueado, animado o con enlaces parciales se sigue dibujando en vivo.
bool CanvasWidget::canUseMoveLayer() const {
    if (m_mode != InteractionMode::LassoMove || m_lassoHasPartialLinks || m_lassoPreviewDelta.isNull()
        || !m_selectedShapeId.isEmpty() || !m_selectedImageId.isEmpty() || !m_selectedTextId.isEmpty())
        return false;
    const auto& images = m_doc.images();
    const auto& shapes = m_doc.shapes();
    return std::none_of(images.cbegin(), images.cend(), [&](const ImageItem& i) {
               return m_selectedImageIds.contains(i.id) && (i.locked || !i.animatedBytes.isEmpty());
           })
        && std::none_of(shapes.cbegin(), shapes.cend(), [&](const ShapeItem& s) {
               return s.locked && (m_selectedShapeIds.contains(s.id)
                                   || isRigidlyAttachedToSelected(s, m_selectedShapeIds));
           });
}

void CanvasWidget::ensureMoveLayer(const QPoint& shift, const QSize& pixels, double dpr) {
    const Viewport& vp = m_doc.viewport();
    const QSet<QString> effectiveShapeIds = effectiveSelectedShapes(m_selectedShapeIds, m_selectedShapeId);
    const auto movesShape = [&](const ShapeItem& s) {
        return s.kind != ShapeKind::ShadedRegion
            && (m_selectedShapeIds.contains(s.id)
                || isRigidlyAttachedToSelected(s, effectiveShapeIds));
    };
    const auto movesStroke = [&](const Stroke& s) {
        return s.tool != ToolType::Highlighter && m_selectedStrokeIds.contains(s.id);
    };
    // Parte de la selección (sin desplazar) que ahora mismo cae dentro de la pantalla.
    const QRect visible = QRect(QPoint(0, 0), pixels).translated(-shift);
    const QRect needed = m_moveLayer.content.isNull() ? visible : visible.intersected(m_moveLayer.content);
    if (m_moveLayer.covers && m_moveLayer.revision == m_doc.revision() && m_moveLayer.vp.x == vp.x
        && m_moveLayer.vp.y == vp.y && m_moveLayer.vp.zoom == vp.zoom
        && (needed.isEmpty() || m_moveLayer.rect.contains(needed)))
        return;

    ++m_moveLayerBuilds;
    const bool anyMovingShape = std::any_of(m_doc.shapes().cbegin(), m_doc.shapes().cend(), movesShape);
    const bool anyMovingStroke = std::any_of(m_doc.strokes().cbegin(), m_doc.strokes().cend(), movesStroke);
    const bool anyMovingInk = anyMovingShape || anyMovingStroke;
    // Las figuras pueden tener rótulos fuera de su marco: con ellas no se acota la capa.
    QRectF contentWorld;
    if (!anyMovingShape) {
        for (const auto& stroke : m_doc.strokes()) {
            const double margin = std::max(16.0, stroke.size * 5.0);
            if (movesStroke(stroke))
                contentWorld |= stroke.bounds.adjusted(-margin, -margin, margin, margin);
        }
    }

    // Holgura de un octavo de pantalla por lado: arrastrar no obliga a rehacerla a cada paso.
    QRect wanted = visible.adjusted(-pixels.width() / 8, -pixels.height() / 8,
                                    pixels.width() / 8, pixels.height() / 8);
    MoveLayer layer;
    if (!contentWorld.isEmpty()) {
        const double handles = 48.0 / vp.zoom; // marco y tiradores
        contentWorld |= m_lassoBounds.adjusted(-handles, -handles, handles, handles);
        const QPointF offset(vp.x, vp.y);
        layer.content = QRectF((contentWorld.topLeft() * vp.zoom + offset) * dpr,
                               (contentWorld.bottomRight() * vp.zoom + offset) * dpr)
                            .toAlignedRect();
        wanted = wanted.intersected(layer.content);
    }
    layer.rect = wanted;
    layer.vp = vp;
    layer.revision = m_doc.revision();
    layer.covers = true;
    const QRectF world((wanted.left() / dpr - vp.x) / vp.zoom, (wanted.top() / dpr - vp.y) / vp.zoom,
                       wanted.width() / dpr / vp.zoom, wanted.height() / dpr / vp.zoom);
    m_moveLayer = {}; // suelta la anterior antes de reservar la nueva
    if (wanted.isEmpty()) {
        m_moveLayer = std::move(layer);
        return;
    }
    const bool hasPdfPage = hasPdfBackground(m_doc.images());
    const QRectF& pageSheet = m_doc.currentPage().notesSheetRect;
    const QRectF sheet = hasPdfPage ? QRectF()
        : (!pageSheet.isEmpty() ? pageSheet : sheetRectForPageFormat(m_doc.pageFormat()));
    if (anyMovingInk) {
        layer.ink = QImage(wanted.size(), QImage::Format_ARGB32_Premultiplied);
        layer.ink.setDevicePixelRatio(dpr);
        layer.ink.fill(Qt::transparent);
        QPainter lp(&layer.ink);
        lp.translate(-wanted.left() / dpr, -wanted.top() / dpr);
        lp.translate(vp.x, vp.y);
        lp.scale(vp.zoom, vp.zoom);
        for (const auto& shape : m_doc.shapes()) {
            if (movesShape(shape) && isLayerVisible(shape.layerId)) {
                lp.save();
                lp.setOpacity(lp.opacity() * layerOpacity(shape.layerId));
                drawByStep(lp, shape.step, [&] { drawShape(lp, shape); });
                lp.restore();
            }
        }
        for (const auto& stroke : m_doc.strokes()) {
            const double margin = std::max(16.0, stroke.size * 5.0);
            if (movesStroke(stroke) && isLayerVisible(stroke.layerId)
                && stroke.bounds.adjusted(-margin, -margin, margin, margin).intersects(world)) {
                lp.save();
                lp.setOpacity(lp.opacity() * layerOpacity(stroke.layerId));
                drawByStep(lp, stroke.step, [&] { drawStroke(lp, stroke); });
                lp.restore();
            }
        }
        // Los textos seleccionados se dibujan en vivo y van debajo del marco; en hojas finitas no recortar el marco.
        layer.hasBox = m_selectedTextIds.isEmpty() && sheet.isEmpty();
        if (layer.hasBox)
            drawLassoSelectionBox(lp, m_lassoBounds, vp.zoom);
    }
    m_moveLayer = std::move(layer);
}

void CanvasWidget::composeFrame(QPainter& p, const QRect& dirty) {
    const double dpr = devicePixelRatioF();
    const QSize pixels(qCeil(width() * dpr), qCeil(height() * dpr));
    const Viewport& vp = m_doc.viewport();

    const bool canFastPan = !m_staticCacheDirty && !m_zooming && !m_staticCache.isNull()
        && m_staticCache.size() == pixels && m_staticCache.devicePixelRatio() == dpr
        && m_cacheViewport.zoom > 0.0 && std::abs(vp.zoom - m_cacheViewport.zoom) < 1e-9
        && (std::abs(vp.x - m_cacheViewport.x) > 1e-6 || std::abs(vp.y - m_cacheViewport.y) > 1e-6);
    if (canFastPan && !scrollStaticCacheToViewport())
        m_staticCacheDirty = true;

    const bool liveHighlight = (m_hasActiveStroke && m_activeStroke.tool == ToolType::Highlighter && m_hlDrawBehindInk)
        || !m_selectedImageId.isEmpty() || !m_selectedImageIds.isEmpty()
        || hasSelectedHighlightStroke(m_doc.strokes(), m_selectedStrokeIds)
        || hasSelectedShadedRegion(m_doc.shapes(), m_selectedShapeIds, m_selectedShapeId);

    const bool stretched = canStretchCache();
    if (m_staticCacheDirty || m_staticCache.size() != pixels || m_staticCache.devicePixelRatio() != dpr
        || (liveHighlight && m_hlBackground.isNull() && !stretched)
        || (m_zooming && !stretched && !staticCacheCurrent()))
        rebuildStaticCache();
    else
        repaintStaleStaticRegion();

    const auto& strokes = m_doc.strokes();
    const auto& shapes = m_doc.shapes();
    const auto& images = m_doc.images();
    const auto& texts = m_doc.texts();
    const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());

    const QImage& baseCache =
        (liveHighlight && !m_hlBackground.isNull()) ? m_hlBackground : m_staticCache;
    if (stretched)
        paintStretchedCache(p);
    else
        blitImageRegion(p, baseCache, dirty, dpr);
    p.translate(vp.x, vp.y);
    p.scale(vp.zoom, vp.zoom);

    const bool hasPdfPage = hasPdfBackground(images);
    const QRectF& pageSheet = m_doc.currentPage().notesSheetRect;
    const QRectF sheet = hasPdfPage ? QRectF()
        : (!pageSheet.isEmpty() ? pageSheet : sheetRectForPageFormat(m_doc.pageFormat()));
    if (!sheet.isEmpty())
        p.setClipRect(sheet, Qt::IntersectClip);

    const bool lightBackdrop = m_doc.currentPage().backdrop
        && m_doc.currentPage().backdrop->isValid()
        && m_doc.currentPage().backdrop->solidColor.lightness() > 140;
    const bool lightHlBg = !theme.isDark || hasPdfPage || lightBackdrop;
    QPointF moveDelta = (m_mode == InteractionMode::LassoMove) ? m_lassoPreviewDelta : QPointF();
    const bool useMoveLayer = canUseMoveLayer();
    QPoint moveShift;
    if (useMoveLayer) {
        // Toda la selección salta por píxeles enteros mientras se arrastra (como el paneo): la letra
        // conserva su nitidez exacta. Al soltar se dibuja en su posición real.
        const double k = vp.zoom * dpr;
        moveShift = QPoint(qRound(moveDelta.x() * k), qRound(moveDelta.y() * k));
        moveDelta = QPointF(moveShift.x() / k, moveShift.y() / k);
        ensureMoveLayer(moveShift, pixels, dpr);
    } else if (m_moveLayer.covers) {
        m_moveLayer = {};
    }
    const auto drawMoveLayer = [&] {
        const QImage& layer = m_moveLayer.ink;
        if (layer.isNull())
            return;
        const QRect src = QRectF(dirty.left() * dpr, dirty.top() * dpr, dirty.width() * dpr, dirty.height() * dpr)
                              .toAlignedRect()
                              .translated(-moveShift - m_moveLayer.rect.topLeft())
                              .intersected(layer.rect());
        if (src.isEmpty())
            return;
        const QPoint at = src.topLeft() + m_moveLayer.rect.topLeft() + moveShift;
        p.save();
        p.resetTransform();
        p.drawImage(QRectF(at.x() / dpr, at.y() / dpr, src.width() / dpr, src.height() / dpr), layer, QRectF(src));
        p.restore();
    };
    auto drawWithDelta = [&](bool locked, auto&& fn) {
        if (!locked && !moveDelta.isNull()) {
            p.save();
            p.translate(moveDelta);
            fn();
            p.restore();
        } else {
            fn();
        }
    };

    // Durante el trazo no hay seleccion: se evita recorrer las listas completas del documento.
    const bool anyShapeSel = !m_selectedShapeIds.isEmpty() || !m_selectedShapeId.isEmpty();
    const bool anyStrokeSel = !m_selectedStrokeIds.isEmpty();
    const bool anyTextSel = !m_selectedTextIds.isEmpty() || !m_selectedTextId.isEmpty();
    const QSet<QString> effectiveShapeIds = anyShapeSel
        ? effectiveSelectedShapes(m_selectedShapeIds, m_selectedShapeId)
        : QSet<QString>();

    syncAnimatedImagePlayers();
    for (const auto& image : images) {
        const bool isSelected = (image.id == m_selectedImageId || m_selectedImageIds.contains(image.id));
        const bool isAnimated = !image.animatedBytes.isEmpty();
        if (!isSelected && !isAnimated)
            continue;
        if (!image.isPdfPage && !isLayerVisible(image.layerId))
            continue;
        const QImage frame = isAnimated ? animatedFrameFor(image) : image.image;
        if (frame.isNull())
            continue;
        auto drawImg = [&] {
            p.save();
            p.setOpacity(p.opacity() * (image.isPdfPage ? 1.0 : layerOpacity(image.layerId)));
            drawByStep(p, image.step, [&] { drawImageItem(p, image, frame); });
            p.restore();
        };
        if (isSelected)
            drawWithDelta(image.locked && image.id != m_selectedImageId, drawImg);
        else
            drawImg();
    }
    for (const auto& shape : shapes) {
        if (!anyShapeSel)
            break;
        if (!isLayerVisible(shape.layerId))
            continue;
        if (shadeFollows(shape, effectiveShapeIds, shapes)) {
            drawWithDelta(false, [&] {
                p.save();
                p.setOpacity(p.opacity() * layerOpacity(shape.layerId));
                drawByStep(p, shape.step, [&] { drawShape(p, shape); });
                p.restore();
            });
        } else if (shape.kind == ShapeKind::ShadedRegion && effectiveShapeIds.contains(shape.id)) {
            drawWithDelta(shape.locked, [&] {
                p.save();
                p.setOpacity(p.opacity() * layerOpacity(shape.layerId));
                drawByStep(p, shape.step, [&] { drawShape(p, shape); });
                p.restore();
            });
        }
    }
    for (const auto& stroke : strokes) {
        if (!anyStrokeSel)
            break;
        if (m_selectedStrokeIds.contains(stroke.id) && stroke.tool == ToolType::Highlighter
            && isLayerVisible(stroke.layerId))
            drawWithDelta(false, [&] {
                p.save();
                p.setOpacity(p.opacity() * layerOpacity(stroke.layerId));
                drawByStep(p, stroke.step, [&] { drawStroke(p, stroke, lightHlBg); });
                p.restore();
            });
    }

    if (m_hasActiveStroke) {
        if (m_liveInkPending) {
            m_liveInk.advance(m_activeStroke, m_liveInkLayer, vp, pixels, dpr);
            m_liveInkPending = false;
        }
        // La predicción son solo 0..2 puntos extra: no se copia el trazo (O(1) por cuadro).
        const QVector<StrokePoint> predicted =
            (m_tipPredictionEnabled && m_activeStroke.hasHardwarePressure)
                ? predictedTipPoints(m_activeStroke, vp.zoom)
                : QVector<StrokePoint>();
        if (m_activeStroke.tool == ToolType::Highlighter
            && (m_pdfHighlightLatched || !m_activePdfHighlightRects.isEmpty())) {
            p.save();
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setCompositionMode(lightHlBg ? QPainter::CompositionMode_Multiply
                                           : QPainter::CompositionMode_SourceOver);
            const double baseOp = (m_activeStroke.opacity >= 0.99 ? 0.24 : 1.0);
            p.setOpacity(std::clamp(m_activeStroke.opacity, 0.0, 1.0) * baseOp);
            p.setPen(Qt::NoPen);
            p.setBrush(m_activeStroke.color);
            for (const QRectF& hr : m_activePdfHighlightRects) {
                const double h = std::clamp(hr.height() * 1.08, 4.0, 120.0);
                const QRectF bar(hr.left(), hr.center().y() - h * 0.5, hr.width(), h);
                p.drawRect(bar);
            }
            p.restore();
        } else if (LiveInkRenderer::eligible(m_activeStroke) && m_liveInk.usable(vp, pixels, dpr)
            && m_liveInkLayer.devicePixelRatio() == dpr) {
            m_liveInk.drawLive(p, m_activeStroke, predicted, m_liveInkLayer, dirty, lightHlBg);
        } else {
            // Camino lento (ya O(n)): se anexan los puntos extra al trazo y se quitan después.
            const qsizetype realSize = m_activeStroke.points.size();
            m_activeStroke.points += predicted;
            drawStroke(p, m_activeStroke, lightHlBg);
            m_activeStroke.points.resize(realSize);
        }
    }

    if (liveHighlight && !m_hlInk.isNull()) {
        p.save();
        p.resetTransform();
        blitImageRegion(p, m_hlInk, dirty, dpr, /*opaque=*/false);
        p.restore();
    }

    if (useMoveLayer) {
        drawMoveLayer();
    } else {
        for (const auto& shape : shapes) {
            if (!anyShapeSel)
                break;
            if (shape.kind != ShapeKind::ShadedRegion && shape.id != m_selectedShapeId
                && isLayerVisible(shape.layerId)
                && (m_selectedShapeIds.contains(shape.id)
                    || isRigidlyAttachedToSelected(shape, effectiveShapeIds)))
                drawWithDelta(shape.locked, [&] {
                    p.save();
                    p.setOpacity(p.opacity() * layerOpacity(shape.layerId));
                    drawByStep(p, shape.step, [&] { drawShape(p, shape); });
                    p.restore();
                });
        }
        for (const auto& stroke : strokes) {
            if (!anyStrokeSel)
                break;
            if (m_selectedStrokeIds.contains(stroke.id) && stroke.tool != ToolType::Highlighter
                && isLayerVisible(stroke.layerId))
                drawWithDelta(false, [&] {
                    p.save();
                    p.setOpacity(p.opacity() * layerOpacity(stroke.layerId));
                    drawByStep(p, stroke.step, [&] { drawStroke(p, stroke); });
                    p.restore();
                });
        }
    }
    for (const auto& item : texts) {
        if (!anyTextSel)
            break;
        if (m_selectedTextIds.contains(item.id) && item.id != m_selectedTextId
            && isLayerVisible(item.layerId))
            drawWithDelta(item.locked, [&] {
                p.save();
                p.setOpacity(p.opacity() * layerOpacity(item.layerId));
                drawByStep(p, item.step, [&] { drawRichTextItem(p, item, theme.isDark); });
                p.restore();
            });
    }

    // Lazo y láser se ven también fuera de la hoja: sus trazos no llevan el recorte de la hoja.
    p.save();
    p.setClipping(false);
    if (m_mode == InteractionMode::LassoDraw || (m_mode == InteractionMode::Erase && m_eraserMode == EraserMode::Area))
        drawLassoPath(p, m_lassoPolygon, vp.zoom);
    if (hasLassoSelection() && !(useMoveLayer && m_moveLayer.hasBox))
        drawLassoSelectionBox(p, m_lassoBounds.translated(moveDelta), vp.zoom);
    p.restore();

    for (const auto& image : images) {
        if (m_selectedImageId.isEmpty())
            break;
        if (image.id == m_selectedImageId) {
            p.save();
            if (std::abs(image.rotationDeg) > 1e-3) {
                const QPointF c = image.rect.center();
                p.translate(c);
                p.rotate(image.rotationDeg);
                p.translate(-c);
            }
            p.setRenderHint(QPainter::Antialiasing, true);
            drawSelectionFrame(p, image.rect, vp.zoom);
            if (!image.locked && !isCroppingImage()) {
                for (const auto& point : {image.rect.topLeft(), image.rect.topRight(),
                                          image.rect.bottomRight(), image.rect.bottomLeft()})
                    drawSelectionHandle(p, point, vp.zoom);
                drawSelectionHandle(p, QPointF(image.rect.center().x(), image.rect.top() - 28.0 / vp.zoom), vp.zoom, SelectionHandle::Turn);
            }
            p.restore();
        }
    }

    drawImageCrop(p, vp.zoom);

    if (m_shapePulseAlpha > 0.0) {
        ShapeItem halo = m_shapePulseShape;
        halo.linePattern = LinePattern::Solid;
        const double expansion = (1.0 - m_shapePulseAlpha) * 12.0 / vp.zoom;
        for (int layer = 3; layer >= 1; --layer) {
            halo.color = kMarkBlue;
            halo.opacity = m_shapePulseAlpha * 0.16;
            halo.size = m_shapePulseShape.size + expansion + layer * 4.0 / vp.zoom;
            drawShape(p, halo);
        }
    }

    if (m_hwTransition.active) {
        const double t = std::clamp(m_hwTransition.progress, 0.0, 1.0);
        if (m_hwTransition.isStrokeMorph) {
            const qsizetype count = std::min(m_hwTransition.fromStrokes.size(),
                                             m_hwTransition.toStrokes.size());
            for (qsizetype i = 0; i < count; ++i) {
                const Stroke& a = m_hwTransition.fromStrokes[i];
                const Stroke& b = m_hwTransition.toStrokes[i];
                if (a.points.size() == b.points.size()) {
                    Stroke morphed = b;
                    morphed.cachedPath = QPainterPath{};
                    morphed.cachedShapeHash = 0;
                    for (qsizetype k = 0; k < morphed.points.size(); ++k) {
                        morphed.points[k].x = a.points[k].x + (b.points[k].x - a.points[k].x) * t;
                        morphed.points[k].y = a.points[k].y + (b.points[k].y - a.points[k].y) * t;
                        morphed.points[k].pressure = a.points[k].pressure
                            + (b.points[k].pressure - a.points[k].pressure) * t;
                    }
                    morphed.bounds = computeBounds(morphed.points, morphed.size * 0.7);
                    drawStroke(p, morphed, lightHlBg);
                } else {
                    const double outA = std::clamp(1.0 - t, 0.0, 1.0);
                    const double inA = std::clamp(t, 0.0, 1.0);
                    if (outA > 0.01) {
                        p.save();
                        p.setOpacity(p.opacity() * outA);
                        drawStroke(p, a, lightHlBg);
                        p.restore();
                    }
                    if (inA > 0.01) {
                        p.save();
                        p.setOpacity(p.opacity() * inA);
                        drawStroke(p, b, lightHlBg);
                        p.restore();
                    }
                }
            }
        } else {
            const double outAlpha = std::clamp(1.0 - t * 1.45, 0.0, 1.0);
            const double inAlpha = std::clamp((t - 0.16) / 0.84, 0.0, 1.0);
            if (outAlpha > 0.01) {
                p.save();
                p.setOpacity(p.opacity() * outAlpha);
                p.translate(0.0, -t * 1.2 / vp.zoom);
                for (const Stroke& s : m_hwTransition.fromStrokes)
                    drawStroke(p, s, lightHlBg);
                p.restore();
            }
            if (inAlpha > 0.01) {
                p.save();
                p.setOpacity(p.opacity() * inAlpha);
                p.translate(0.0, (1.0 - t) * 2.5 / vp.zoom);
                for (const TextItem& item : texts) {
                    if (m_hwTransition.hiddenTextIds.contains(item.id))
                        drawRichTextItem(p, item, theme.isDark);
                }
                p.restore();
            }
        }
    }

    if (m_hasActiveShape)
        drawShape(p, m_activeShape);
    if (const auto* selected = findShapeById(m_selectedShapeId)) {
        if (selected->kind != ShapeKind::ShadedRegion
            && (!m_hasActiveShape || selected->id != m_activeShape.id))
            drawShape(p, *selected);
        drawSelectionOverlay(p, *selected, vp.zoom, m_tool == ToolType::Select, activeFiniteSheetRect());
    }

    if (m_polylineActive && m_polylineSnapClose && !m_polylineVertices.isEmpty()) {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(kMarkBlue, 2.0 / vp.zoom));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(m_polylineVertices.front(), 10.0 / vp.zoom, 10.0 / vp.zoom);
    }

    for (const auto& item : texts) {
        if (m_selectedTextId.isEmpty())
            break;
        if (item.id != m_selectedTextId)
            continue;
        // Mientras se edita en línea, el editor muestra el texto: no pintarlo debajo (evita el "doble").
        const bool beingEdited = m_textEditor && !m_textEditor->editingId.isEmpty()
            && m_textEditor->editingId == item.id;
        if (beingEdited)
            break;
        drawRichTextItem(p, item, theme.isDark);
        const QPolygonF quad = textOrientedQuad(item);
        if (quad.size() != 4)
            continue;
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        drawSelectionFrame(p, quad, vp.zoom);
        if (!item.locked) {
            // 4 esquinas: escalan fontSize (y wrapWidth) proporcionalmente.
            for (const auto& pt : quad)
                drawSelectionHandle(p, pt, vp.zoom);
            // 2 tiradores laterales: ancho de columna en vivo (solo texto libre, no fórmulas LaTeX).
            if (!item.isLatex) {
                p.setPen(QPen(kMarkBlue, 1.75 / vp.zoom));
                p.setBrush(Qt::white);
                // En letra pequeña se acortan: si no, tapan el texto.
                const double half = std::clamp(vecLength(quad[3] - quad[0]) * 0.22, 3.0 / vp.zoom, 9.0 / vp.zoom);
                const QPointF out = quad[1] == quad[0]
                    ? QPointF() : (quad[1] - quad[0]) / vecLength(quad[1] - quad[0]) * (3.0 / vp.zoom); // por fuera de las letras
                const QPointF sideMid[2]{(quad[0] + quad[3]) * 0.5 - out, (quad[1] + quad[2]) * 0.5 + out};
                for (const QPointF& mid : sideMid) {
                    p.drawRoundedRect(QRectF(mid.x() - 3.0 / vp.zoom, mid.y() - half, 6.0 / vp.zoom, 2.0 * half),
                                      3.0 / vp.zoom, 3.0 / vp.zoom);
                }
            }
            // 1 tirador de rotación a 22 px del borde superior.
            const QPointF edge = quad[1] - quad[0];
            const double edgeLen = vecLength(edge);
            QPointF normal = edgeLen > 1e-6
                ? QPointF(edge.y(), -edge.x()) / edgeLen : QPointF(0.0, -1.0);
            if (normal.y() > 0.0)
                normal = -normal;
            const QPointF topMid = (quad[0] + quad[1]) * 0.5;
            drawSelectionHandle(p, topMid + normal * (22.0 / vp.zoom), vp.zoom, SelectionHandle::Turn);
        }
        p.restore();
    }

    if (!m_hoveredNoteAnchorId.isEmpty()) {
        for (const auto& na : m_doc.noteAnchors()) {
            if (na.id == m_hoveredNoteAnchorId) {
                drawNoteAnchor(p, na, true);
                break;
            }
        }
    }
    if (!m_pdfRegionSelection.isEmpty()) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        QColor fillCol = kMarkBlue;
        fillCol.setAlphaF(0.10);
        p.setBrush(fillCol);
        p.setPen(QPen(kMarkBlue, 1.0 / vp.zoom));
        p.drawRoundedRect(m_pdfRegionSelection, 5.0 / vp.zoom, 5.0 / vp.zoom);
        p.restore();
    }

    p.save();
    p.setClipping(false);
    p.setRenderHint(QPainter::Antialiasing);
    drawLaser(p, vp.zoom);

    drawSmartGuides(p, m_activeGuides, vp.zoom);
    drawAppearing(p);
    drawStepBadges(p);
    drawScenes(p);
    drawAudienceZoom(p);
    p.restore();

    if (m_showEraserCursor) {
        // El recorte de la hoja no aplica al cursor: fuera de la hoja también hay que verlo.
        p.save();
        p.setClipping(false);
        p.setRenderHint(QPainter::Antialiasing);
        QPen pen(kMarkBlue);
        pen.setCosmetic(true);
        pen.setWidthF(1.3);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(m_eraserWorldPos, m_eraserSize / 2.0, m_eraserSize / 2.0);
        p.restore();
    }

    if (m_showPenCursor && tabletUi() && (m_tabletPointerVisible || m_presentationMode)) {
        p.save();
        p.resetTransform();
        p.setClipping(false);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QPointF tip = m_hoverWorldPos * vp.zoom + QPointF(vp.x, vp.y);
        p.translate(tip);
        const ThemeConfig curTheme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
        const QColor rim = curTheme.isDark ? QColor(15, 23, 42, 220) : QColor(255, 255, 255, 235);
        static constexpr double kScale[3] = {0.75, 1.0, 1.5};
        const double sc = kScale[std::clamp(m_cursorSize, 0, 2)];
        if (m_tool == ToolType::Laser) {
            const double r = std::clamp(6.0 * laserScale(), 3.0, 18.0);
            QColor glow = m_laserColor;
            glow.setAlpha(85);
            p.setPen(Qt::NoPen);
            p.setBrush(glow);
            p.drawEllipse(QPointF(), r * 2.2, r * 2.2);
            p.setBrush(m_laserColor);
            p.drawEllipse(QPointF(), r, r);
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(), r * 0.4, r * 0.4);
        } else if (m_tool == ToolType::Highlighter) {
            p.scale(sc, sc);
            p.rotate(-35.0);
            QColor hl = toolColor(ToolType::Highlighter);
            hl.setAlphaF(0.68f);
            p.setPen(QPen(rim, 1.8));
            p.setBrush(hl);
            p.drawRoundedRect(QRectF(-8.0, -3.5, 16.0, 7.0), 2.5, 2.5);
            p.setPen(QPen(curTheme.isDark ? QColor("#f8fafc") : QColor("#18181b"), 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(-8.0, -3.5, 16.0, 7.0), 2.5, 2.5);
        } else if (m_tool == ToolType::Shape || m_tool == ToolType::Polyline) {
            p.scale(sc, sc);
            p.setPen(QPen(rim, 3.2, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(-10.0, 0.0), QPointF(10.0, 0.0));
            p.drawLine(QPointF(0.0, -10.0), QPointF(0.0, 10.0));
            p.setPen(QPen(kMarkBlue, 1.5, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(-10.0, 0.0), QPointF(10.0, 0.0));
            p.drawLine(QPointF(0.0, -10.0), QPointF(0.0, 10.0));
            p.setPen(Qt::NoPen);
            p.setBrush(kMarkBlue);
            p.drawEllipse(QPointF(), 2.0, 2.0);
        } else if (m_tool == ToolType::Text) {
            p.scale(sc, sc);
            const QColor ink = curTheme.isDark ? QColor("#f8fafc") : QColor("#18181b");
            auto drawIBeam = [&] {
                p.drawLine(QPointF(0.0, -9.0), QPointF(0.0, 9.0));
                p.drawLine(QPointF(-4.0, -9.0), QPointF(4.0, -9.0));
                p.drawLine(QPointF(-4.0, 9.0), QPointF(4.0, 9.0));
            };
            p.setPen(QPen(rim, 3.2, Qt::SolidLine, Qt::RoundCap));
            drawIBeam();
            p.setPen(QPen(ink, 1.5, Qt::SolidLine, Qt::RoundCap));
            drawIBeam();
        } else {
            p.scale(sc, sc);
            const QColor ink = resolveAdaptableInkColor(m_color, curTheme.isDark);
            paintPointer(p, PointerStyle(std::clamp(m_cursorStyle, 0, kPointerCount - 1)), ink, curTheme.isDark);
        }
        p.restore();
    }

    if (m_textEditor && m_textEditor->isVisible()) {
        QString raw = m_textEditor->text().trimmed();
        bool showLatexPreview = m_textEditor->draft.isLatex;
        if (raw.startsWith(QStringLiteral("$$")) && raw.endsWith(QStringLiteral("$$")) && raw.size() >= 5) {
            raw = raw.mid(2, raw.size() - 4).trimmed();
            showLatexPreview = true;
        } else if (raw.startsWith(QStringLiteral("\\[")) && raw.endsWith(QStringLiteral("\\]")) && raw.size() >= 5) {
            raw = raw.mid(2, raw.size() - 4).trimmed();
            showLatexPreview = true;
        } else if (raw.startsWith(QLatin1Char('$')) && raw.endsWith(QLatin1Char('$')) && raw.size() >= 3) {
            raw = raw.mid(1, raw.size() - 2).trimmed();
            showLatexPreview = true;
        }
        if (showLatexPreview) {
            p.save();
            p.resetTransform();
            p.setRenderHint(QPainter::Antialiasing, true);
            const double previewPx = std::clamp(m_textEditor->draft.fontSize * vp.zoom, 20.0, 56.0);
            const QSizeF formulaSz = raw.isEmpty() ? QSizeF() : measureLatexFormula(raw, previewPx, true);
            const bool valid = formulaSz.isValid() && formulaSz.width() > 0.0 && formulaSz.height() > 0.0;
            const double padX = 18.0;
            const double padY = 14.0;
            const double cardW = valid ? std::clamp(formulaSz.width() + padX * 2.0, 120.0, double(width()) - 24.0) : 210.0;
            const double cardH = valid ? std::clamp(formulaSz.height() + padY * 2.0 + 10.0, 48.0, 260.0) : 44.0;
            const QRect edRect = m_textEditor->geometry();
            double cx = std::clamp(double(edRect.left()), 12.0, std::max(12.0, double(width()) - cardW - 12.0));
            double cy = double(edRect.top()) - cardH - 10.0;
            if (cy < 12.0)
                cy = double(edRect.bottom()) + 10.0;
            const QRectF card(cx, cy, cardW, cardH);

            const EditorPalette pal = editorPaletteFor(m_uiDarkMode);
            p.setPen(QPen(pal.border, 1.0));
            p.setBrush(pal.panel);
            p.drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), tokens::radius::Row, tokens::radius::Row);

            if (valid) {
                const double scale = std::min(1.0,
                    std::min((cardW - padX * 2.0) / std::max(1.0, formulaSz.width()),
                             (cardH - padY * 2.0) / std::max(1.0, formulaSz.height())));
                const QPointF origin(card.center().x() - (formulaSz.width() * scale) * 0.5,
                                     card.center().y() - (formulaSz.height() * scale) * 0.5);
                p.save();
                p.translate(origin);
                if (scale < 0.999)
                    p.scale(scale, scale);
                drawLatexFormula(p, QPointF(0.0, 0.0), raw, previewPx, inkOnPanel(m_textEditor->draft.color, pal), true);
                p.restore();
            } else {
                p.setFont(editorFont(13.0, QFont::Medium));
                p.setPen(pal.text2);
                p.drawText(card.adjusted(16.0, 0.0, -16.0, 0.0), Qt::AlignVCenter | Qt::AlignLeft,
                           raw.isEmpty() ? QStringLiteral("Aquí verás la fórmula")
                                         : QStringLiteral("Falta completar la fórmula"));
            }
            p.restore();
        }
    }
    if (m_hoveredPdfLink.valid()) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF wr = m_hoveredPdfLink.worldRect;
        const QRectF sr(wr.left() * vp.zoom + vp.x, wr.top() * vp.zoom + vp.y,
                        wr.width() * vp.zoom, wr.height() * vp.zoom);
        QColor over = kMarkBlue;
        over.setAlpha(36);
        p.setPen(QPen(kMarkBlue, 1.0));
        p.setBrush(over);
        p.drawRoundedRect(sr.adjusted(-2.0, -1.0, 2.0, 1.0), 4.0, 4.0);

        const QString tip = m_hoveredPdfLink.notebookPageIndex >= 0
            ? QStringLiteral("Ir a pág. %1").arg(m_hoveredPdfLink.notebookPageIndex + 1)
            : (m_hoveredPdfLink.url.host().isEmpty() ? m_hoveredPdfLink.url.toString() : m_hoveredPdfLink.url.host());
        const EditorPalette pal = editorPaletteFor(m_uiDarkMode);
        const QFont f = editorFont(13.0, QFont::Medium);
        p.setFont(f);
        const QFontMetricsF fm(f);
        const double tw = std::min(260.0, fm.horizontalAdvance(tip) + 24.0);
        const double th = 28.0;
        double tx = std::clamp(sr.center().x() - tw * 0.5, 8.0, std::max(8.0, double(width()) - tw - 8.0));
        double ty = sr.top() - th - 6.0;
        if (ty < 8.0)
            ty = sr.bottom() + 6.0;
        const QRectF pill(tx, ty, tw, th);
        p.setPen(QPen(pal.border, 1.0));
        p.setBrush(pal.panel);
        p.drawRoundedRect(pill, th * 0.5, th * 0.5);
        p.setPen(pal.text);
        p.drawText(pill.adjusted(6.0, 0.0, -6.0, 0.0), Qt::AlignCenter,
                   fm.elidedText(tip, Qt::ElideRight, int(tw - 12.0)));
        p.restore();
    }
}

double CanvasWidget::laserScale() const {
    constexpr double kBase = 4.0;
    return m_laserBank.widths[size_t(std::clamp(m_laserBank.activeSlot, 0, 2))] / kBase;
}

// Se ve entero todo el tiempo elegido y se va al final.
double CanvasWidget::laserFade(const LaserLine& line, qint64 now) const {
    if (!line.releasedMs)
        return 1.0;
    const double lasts = m_laserMode == LaserMode::Dot ? 180.0 : m_laserDurationMs, leaving = std::min(400.0, lasts);
    return std::clamp((lasts - double(now - line.releasedMs)) / leaving, 0.0, 1.0);
}

void CanvasWidget::tickLaser() {
    const qint64 now = nowMs();
    bool moving = m_mode == InteractionMode::LaserTrail;
    for (qsizetype i = 0; i < m_laserLines.size(); ++i) {
        LaserLine& line = m_laserLines[i];
        // Si algo cortó el gesto sin soltarlo, también se apaga.
        if (!line.releasedMs && !(m_mode == InteractionMode::LaserTrail && i == m_laserLines.size() - 1))
            line.releasedMs = now;
        moving = moving || laserFade(line, now) < 1.0;
    }
    m_laserLines.removeIf([&](const LaserLine& line) { return laserFade(line, now) <= 0.0; });
    if (m_laserLines.isEmpty())
        m_laserTimer->stop();
    if (moving)
        updateLaserDirtyRect();
}

void CanvasWidget::drawLaser(QPainter& p, double zoom) const {
    const qint64 now = nowMs();
    const double unit = laserScale() / zoom;
    const auto ink = [this](double alpha) {
        QColor c = m_laserColor;
        c.setAlphaF(float(alpha));
        return c;
    };
    const auto core = [this](double alpha) { // casi blanco, con un punto del color
        const auto mix = [](double v) { return float(0.85 + 0.15 * v); };
        return QColor::fromRgbF(mix(m_laserColor.redF()), mix(m_laserColor.greenF()), mix(m_laserColor.blueF()), float(alpha));
    };
    for (const LaserLine& line : m_laserLines) {
        const double fade = laserFade(line, now);
        const QVector<QPointF>& pts = line.points;
        if (fade <= 0.02 || pts.isEmpty())
            continue;
        if (pts.size() > 1) {
            QPainterPath path(pts.first());
            for (qsizetype i = 1; i + 1 < pts.size(); ++i)
                path.quadTo(pts[i], (pts[i] + pts[i + 1]) * 0.5);
            path.lineTo(pts.last());
            for (const auto& [color, width] : {std::pair{ink(fade * 0.22), 14.0}, std::pair{ink(fade * 0.65), 6.2},
                                               std::pair{core(fade * 0.98), 2.2}})
                p.strokePath(path, QPen(color, width * unit, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            if (line.releasedMs) // la punta brilla solo mientras se señala
                continue;
        }
        p.setPen(Qt::NoPen);
        for (const auto& [color, radius] : {std::pair{ink(fade * 0.10), 12.8}, std::pair{ink(fade * 0.24), 9.4},
                                            std::pair{ink(fade * 0.55), 6.0}, std::pair{core(fade), 2.6}}) {
            p.setBrush(color);
            p.drawEllipse(pts.last(), radius * unit, radius * unit);
        }
    }
}

QRect CanvasWidget::laserTrailScreenRect() const {
    QRectF box;
    for (const LaserLine& line : m_laserLines)
        for (const QPointF& at : line.points)
            box = box.isNull() ? QRectF(at, QSizeF(1e-6, 1e-6))
                               : QRectF(QPointF(std::min(box.left(), at.x()), std::min(box.top(), at.y())),
                                        QPointF(std::max(box.right(), at.x()), std::max(box.bottom(), at.y())));
    if (box.isNull())
        return {};
    const Viewport& vp = m_doc.viewport();
    const double margin = 14.0 * laserScale() + 4.0;
    return QRectF(box.topLeft() * vp.zoom + QPointF(vp.x, vp.y), box.size() * vp.zoom)
        .adjusted(-margin, -margin, margin, margin)
        .toAlignedRect()
        .intersected(rect());
}

void CanvasWidget::updateLaserDirtyRect() {
    const QRect next = laserTrailScreenRect();
    const QRect dirty = m_lastLaserRect.isEmpty()
        ? next
        : (next.isEmpty() ? m_lastLaserRect : m_lastLaserRect.united(next));
    m_lastLaserRect = next;
    if (!dirty.isEmpty())
        update(dirty);
}

void CanvasWidget::clearEraserCursor() {
    if (!m_showEraserCursor)
        return;
    m_showEraserCursor = false;
    if (!m_eraserCursorRect.isEmpty())
        update(m_eraserCursorRect);
    m_eraserCursorRect = {};
}

void CanvasWidget::updateEraserCursor(const QPointF& world, bool visible) {
    if (!visible) {
        clearEraserCursor();
        return;
    }
    const Viewport& vp = m_doc.viewport();
    const QPointF center = world * vp.zoom + QPointF(vp.x, vp.y);
    const double radius = m_eraserSize * vp.zoom / 2.0 + 4.0;
    const QRect dirty = QRectF(center - QPointF(radius, radius), QSizeF(radius * 2.0, radius * 2.0))
                            .toAlignedRect();
    if (m_showEraserCursor && dirty == m_eraserCursorRect
        && pointDistance(world, m_eraserWorldPos) * vp.zoom < 0.5)
        return;
    if (m_showEraserCursor && !m_eraserCursorRect.isEmpty())
        update(m_eraserCursorRect);
    m_eraserWorldPos = world;
    m_showEraserCursor = true;
    m_eraserCursorRect = dirty;
    update(dirty);
}

void CanvasWidget::clearPenCursor() {
    if (!m_showPenCursor)
        return;
    m_showPenCursor = false;
    if (!m_penCursorRect.isEmpty())
        update(m_penCursorRect);
    m_penCursorRect = {};
}

void CanvasWidget::updatePenCursor(const QPointF& world, bool visible) {
    if (!tabletUi() || (!m_tabletPointerVisible && !m_presentationMode)) {
        // En escritorio (o tableta con puntero personalizado desactivado) no repintar en cada hover.
        m_hoverWorldPos = world;
        clearPenCursor();
        Q_UNUSED(visible);
        return;
    }
    if (!visible) {
        clearPenCursor();
        return;
    }
    const Viewport& vp = m_doc.viewport();
    const QPointF tip = world * vp.zoom + QPointF(vp.x, vp.y);
    static constexpr double kScale[3] = {0.75, 1.0, 1.5};
    const double sc = kScale[std::clamp(m_cursorSize, 0, 2)];
    const int pad = int(std::ceil(std::max(36.0 * sc, 16.0 * laserScale()))) + 6;
    const QRect dirty = QRectF(tip.x() - pad, tip.y() - pad, pad * 2.0, pad * 2.0)
        .toAlignedRect()
        .intersected(rect());
    if (m_showPenCursor && dirty == m_penCursorRect && pointDistance(world, m_hoverWorldPos) * vp.zoom < 0.75)
        return;
    const QRect prev = m_showPenCursor ? m_penCursorRect : QRect();
    m_hoverWorldPos = world;
    m_showPenCursor = true;
    m_penCursorRect = dirty;
    if (m_streamMode) {
        const QRect combined = prev.isEmpty() ? dirty : prev.united(dirty);
        if (!combined.isEmpty())
            requestInkUpdate(combined);
    } else {
        if (!prev.isEmpty())
            update(prev);
        if (!dirty.isEmpty())
            update(dirty);
    }
}

QRect CanvasWidget::shapeScreenDirtyRect(const ShapeItem& shape) const {
    const Viewport& vp = m_doc.viewport();
    if (vp.zoom <= 0.0)
        return {};
    const QRectF wb = shape.bounds.isNull() ? computeShapeBounds(shape) : shape.bounds;
    if (wb.isNull())
        return {};
    const int pad = int(std::ceil(shape.size * vp.zoom)) + 48;
    const QPointF offset(vp.x, vp.y);
    return QRectF(wb.topLeft() * vp.zoom + offset, wb.bottomRight() * vp.zoom + offset)
        .toAlignedRect()
        .adjusted(-pad, -pad, pad, pad)
        .intersected(rect());
}

QRect CanvasWidget::shapePulseRect() const {
    const Viewport& vp = m_doc.viewport();
    const auto bounds = computeShapeBounds(m_shapePulseShape);
    const QPointF offset(vp.x, vp.y);
    return QRectF(bounds.topLeft() * vp.zoom + offset, bounds.bottomRight() * vp.zoom + offset)
        .adjusted(-28, -28, 28, 28)
        .toAlignedRect();
}

void CanvasWidget::renderWorldRegion(QPainter& p, const QRectF& worldRect, const QRectF& targetRect,
                                     bool includeActive,
                                     const std::function<bool(QPainter&, const ImageItem&)>& pdfPainter,
                                     const std::function<bool(int step)>& hidden) const {
    if (worldRect.isEmpty() || targetRect.isEmpty() || worldRect.width() <= 1e-3 || worldRect.height() <= 1e-3)
        return;
    const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
    const auto& images = m_doc.images();
    const bool hasPdfPage = hasPdfBackground(images);
    const QRectF& pageSheet = m_doc.currentPage().notesSheetRect;
    const QRectF sheet = hasPdfPage ? QRectF()
        : (!pageSheet.isEmpty() ? pageSheet : sheetRectForPageFormat(m_doc.pageFormat()));
    const bool finiteSheet = hasPdfPage || !sheet.isEmpty();
    const QColor deskColor = (m_uiDarkMode || theme.isDark) ? QColor("#0b0b0d") : QColor("#f2f2f6");
    const double sx = targetRect.width() / worldRect.width();
    const double sy = targetRect.height() / worldRect.height();
    const double zoom = std::min(sx, sy);

    p.save();
    p.setClipRect(targetRect, Qt::IntersectClip);
    p.fillRect(targetRect, finiteSheet ? deskColor : theme.background);
    p.translate(targetRect.left(), targetRect.top());
    p.scale(sx, sy);
    p.translate(-worldRect.left(), -worldRect.top());

    const auto& backdrop = m_doc.currentPage().backdrop;
    const bool hasBackdrop = backdrop && backdrop->isValid();
    const ThemeConfig pageTheme = hasBackdrop ? effectiveThemeConfig(theme.id, backdrop->solidColor) : theme;

    if (hasPdfPage) {
        // Sin cuadrícula de pizarra detrás del PDF.
    } else if (sheet.isEmpty()) {
        if (hasBackdrop)
            drawPageBackdrop(p, worldRect, *backdrop);
        drawBackgroundTemplate(p, backgroundTemplate(), pageTheme, Viewport{0.0, 0.0, zoom}, worldRect, templateScale());
    } else {
        p.fillRect(sheet, theme.background);
        if (hasBackdrop)
            drawPageBackdrop(p, sheet, *backdrop);
        p.save();
        p.setClipRect(sheet, Qt::IntersectClip);
        drawBackgroundTemplate(p, backgroundTemplate(), pageTheme, Viewport{0.0, 0.0, zoom},
                               sheet.intersected(worldRect), templateScale(), sheet);
        p.restore();
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(theme.isDark ? QColor(255, 255, 255, 38) : QColor(15, 23, 42, 36), 1.2 / std::max(0.05, zoom)));
        p.drawRect(sheet);
        p.setClipRect(sheet, Qt::IntersectClip);
    }

    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    const QRectF cull = worldRect.adjusted(-8.0 / std::max(0.05, zoom), -8.0 / std::max(0.05, zoom),
                                           8.0 / std::max(0.05, zoom), 8.0 / std::max(0.05, zoom));
    const double dpr = std::max(1.0, p.device() ? p.device()->devicePixelRatioF() : devicePixelRatioF());
    const Viewport magVp{targetRect.left() - worldRect.left() * zoom,
                         targetRect.top() - worldRect.top() * zoom, zoom};
    for (const auto& image : images) {
        if (!image.isPdfPage || !image.rect.intersects(cull))
            continue;
        p.fillRect(image.rect, Qt::white);
        p.save();
        p.setOpacity(p.opacity() * image.opacity);
        if (!pdfPainter || !pdfPainter(p, image))
            drawPdfPage(p, image, magVp, dpr, cull, !m_zooming);
        p.restore();
    }

    const bool lightHlBg = !pageTheme.isDark || hasPdfPage;
    const QPointF moveDelta = (m_mode == InteractionMode::LassoMove) ? m_lassoPreviewDelta : QPointF();
    const QSet<QString> effectiveShapeIds = !moveDelta.isNull()
        ? effectiveSelectedShapes(m_selectedShapeIds, m_selectedShapeId)
        : QSet<QString>();
    const auto draw = [&](int step, const auto& item) {
        if (!hidden)
            drawByStep(p, step, item);
        else if (!hidden(step))
            item();
    };
    const auto drawMoved = [&](bool moves, const auto& item) {
        if (moves && !moveDelta.isNull()) {
            p.save();
            p.translate(moveDelta);
            item();
            p.restore();
        } else {
            item();
        }
    };
    const auto imageMoves = [&](const ImageItem& img) {
        return !moveDelta.isNull() && !img.locked && !img.isPdfPage
            && (img.id == m_selectedImageId || m_selectedImageIds.contains(img.id));
    };
    const auto strokeMoves = [&](const Stroke& st) {
        return !moveDelta.isNull() && m_selectedStrokeIds.contains(st.id);
    };
    const auto shapeMoves = [&](const ShapeItem& sh) {
        if (moveDelta.isNull() || sh.locked)
            return false;
        return effectiveShapeIds.contains(sh.id)
            || shadeFollows(sh, effectiveShapeIds, m_doc.shapes())
            || isRigidlyAttachedToSelected(sh, effectiveShapeIds);
    };
    const auto textMoves = [&](const TextItem& t) {
        return !moveDelta.isNull() && !t.locked
            && (t.id == m_selectedTextId || m_selectedTextIds.contains(t.id));
    };
    const auto frameFor = [&](const ImageItem& img) -> QImage {
        return !img.animatedBytes.isEmpty() ? animatedFrameFor(img) : img.image;
    };
    const auto worldBoundsFor = [&](const QRectF& b, bool moves) {
        return moves ? b.translated(moveDelta) : b;
    };
    const auto& pageLayers = m_doc.currentPage().layers;
    const bool singlePlainLayer = pageLayers.isEmpty()
        || (pageLayers.size() == 1 && pageLayers.first().visible && pageLayers.first().opacity >= 0.999);
    if (singlePlainLayer) {
        for (const auto& image : images) {
            if (image.isPdfPage)
                continue;
            const QImage frame = frameFor(image);
            const bool mv = imageMoves(image);
            if (!frame.isNull() && worldBoundsFor(image.rect, mv).intersects(cull))
                draw(image.step, [&] { drawMoved(mv, [&] { drawImageItem(p, image, frame); }); });
        }
        for (const auto& shape : m_doc.shapes()) {
            const bool mv = shapeMoves(shape);
            if (shape.kind == ShapeKind::ShadedRegion && worldBoundsFor(shape.bounds, mv).intersects(cull))
                draw(shape.step, [&] { drawMoved(mv, [&] { drawShape(p, shape); }); });
        }
        auto drawHl = [&] {
            for (const auto& stroke : m_doc.strokes()) {
                const bool mv = strokeMoves(stroke);
                if (stroke.tool == ToolType::Highlighter && worldBoundsFor(stroke.bounds, mv).intersects(cull))
                    draw(stroke.step, [&] { drawMoved(mv, [&] { drawStroke(p, stroke, lightHlBg); }); });
            }
        };
        auto drawShapesFg = [&] {
            for (const auto& shape : m_doc.shapes()) {
                const bool mv = shapeMoves(shape);
                if (shape.kind != ShapeKind::ShadedRegion && worldBoundsFor(shape.bounds, mv).intersects(cull))
                    draw(shape.step, [&] { drawMoved(mv, [&] { drawShape(p, shape); }); });
            }
        };
        auto drawInk = [&] {
            for (const auto& stroke : m_doc.strokes()) {
                const bool mv = strokeMoves(stroke);
                if (stroke.tool != ToolType::Highlighter && worldBoundsFor(stroke.bounds, mv).intersects(cull))
                    draw(stroke.step, [&] { drawMoved(mv, [&] { drawStroke(p, stroke, lightHlBg); }); });
            }
        };
        if (m_hlDrawBehindInk) {
            drawHl();
            drawShapesFg();
            drawInk();
        } else {
            drawShapesFg();
            drawInk();
            drawHl();
        }
        if (includeActive) {
            if (m_hasActiveStroke && !m_activeStroke.points.isEmpty())
                drawStroke(p, m_activeStroke, lightHlBg);
            if (m_hasActiveShape)
                drawShape(p, m_activeShape);
        }
        for (const auto& item : m_doc.texts()) {
            const bool mv = textMoves(item);
            if (item.bounds.isEmpty() || worldBoundsFor(item.bounds, mv).intersects(cull))
                draw(item.step, [&] { drawMoved(mv, [&] { drawRichTextItem(p, item, pageTheme.isDark); }); });
        }
    } else {
        for (const auto& layer : pageLayers) {
            if (!layer.visible)
                continue;
            p.save();
            p.setOpacity(p.opacity() * std::clamp(layer.opacity, 0.05, 1.0));
            for (const auto& image : images) {
                if (image.isPdfPage || itemLayerKey(image.layerId) != layer.id)
                    continue;
                const QImage frame = frameFor(image);
                const bool mv = imageMoves(image);
                if (!frame.isNull() && worldBoundsFor(image.rect, mv).intersects(cull))
                    draw(image.step, [&] { drawMoved(mv, [&] { drawImageItem(p, image, frame); }); });
            }
            for (const auto& shape : m_doc.shapes()) {
                const bool mv = shapeMoves(shape);
                if (shape.kind == ShapeKind::ShadedRegion && itemLayerKey(shape.layerId) == layer.id
                    && worldBoundsFor(shape.bounds, mv).intersects(cull))
                    draw(shape.step, [&] { drawMoved(mv, [&] { drawShape(p, shape); }); });
            }
            auto drawHl = [&] {
                for (const auto& stroke : m_doc.strokes()) {
                    const bool mv = strokeMoves(stroke);
                    if (stroke.tool == ToolType::Highlighter && itemLayerKey(stroke.layerId) == layer.id
                        && worldBoundsFor(stroke.bounds, mv).intersects(cull))
                        draw(stroke.step, [&] { drawMoved(mv, [&] { drawStroke(p, stroke, lightHlBg); }); });
                }
            };
            auto drawShapesFg = [&] {
                for (const auto& shape : m_doc.shapes()) {
                    const bool mv = shapeMoves(shape);
                    if (shape.kind != ShapeKind::ShadedRegion && itemLayerKey(shape.layerId) == layer.id
                        && worldBoundsFor(shape.bounds, mv).intersects(cull))
                        draw(shape.step, [&] { drawMoved(mv, [&] { drawShape(p, shape); }); });
                }
            };
            auto drawInk = [&] {
                for (const auto& stroke : m_doc.strokes()) {
                    const bool mv = strokeMoves(stroke);
                    if (stroke.tool != ToolType::Highlighter && itemLayerKey(stroke.layerId) == layer.id
                        && worldBoundsFor(stroke.bounds, mv).intersects(cull))
                        draw(stroke.step, [&] { drawMoved(mv, [&] { drawStroke(p, stroke, lightHlBg); }); });
                }
            };
            if (m_hlDrawBehindInk) {
                drawHl();
                drawShapesFg();
                drawInk();
            } else {
                drawShapesFg();
                drawInk();
                drawHl();
            }
            if (includeActive) {
                if (m_hasActiveStroke && !m_activeStroke.points.isEmpty() && itemLayerKey(m_activeStroke.layerId) == layer.id)
                    drawStroke(p, m_activeStroke, lightHlBg);
                if (m_hasActiveShape && itemLayerKey(m_activeShape.layerId) == layer.id)
                    drawShape(p, m_activeShape);
            }
            for (const auto& item : m_doc.texts()) {
                const bool mv = textMoves(item);
                if (itemLayerKey(item.layerId) == layer.id
                    && (item.bounds.isEmpty() || worldBoundsFor(item.bounds, mv).intersects(cull)))
                    draw(item.step, [&] { drawMoved(mv, [&] { drawRichTextItem(p, item, pageTheme.isDark); }); });
            }
            p.restore();
        }
    }
    p.restore();
}

void CanvasWidget::renderWorldActiveOverlay(QPainter& p, const QRectF& worldRect, const QRectF& targetRect) const {
    if ((!m_hasActiveStroke || m_activeStroke.points.isEmpty()) && !m_hasActiveShape)
        return;
    if (worldRect.isEmpty() || targetRect.isEmpty() || worldRect.width() <= 1e-3 || worldRect.height() <= 1e-3)
        return;
    const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
    const bool hasPdfPage = hasPdfBackground(m_doc.images());
    const QRectF& pageSheet = m_doc.currentPage().notesSheetRect;
    const QRectF sheet = hasPdfPage ? QRectF()
        : (!pageSheet.isEmpty() ? pageSheet : sheetRectForPageFormat(m_doc.pageFormat()));
    const auto& backdrop = m_doc.currentPage().backdrop;
    const bool hasBackdrop = backdrop && backdrop->isValid();
    const ThemeConfig pageTheme = hasBackdrop ? effectiveThemeConfig(theme.id, backdrop->solidColor) : theme;
    const bool lightHlBg = !pageTheme.isDark || hasPdfPage;
    const double sx = targetRect.width() / worldRect.width();
    const double sy = targetRect.height() / worldRect.height();

    p.save();
    p.setClipRect(targetRect, Qt::IntersectClip);
    p.translate(targetRect.left(), targetRect.top());
    p.scale(sx, sy);
    p.translate(-worldRect.left(), -worldRect.top());
    if (!sheet.isEmpty())
        p.setClipRect(sheet, Qt::IntersectClip);

    const auto& pageLayers = m_doc.currentPage().layers;
    const auto layerOpacityFor = [&](const QString& layerId) -> double {
        if (pageLayers.isEmpty())
            return 1.0;
        const QString key = itemLayerKey(layerId);
        for (const auto& layer : pageLayers) {
            if (layer.id == key)
                return layer.visible ? std::clamp(layer.opacity, 0.05, 1.0) : 0.0;
        }
        return 1.0;
    };

    if (m_hasActiveShape) {
        const double alpha = layerOpacityFor(m_activeShape.layerId);
        if (alpha > 0.0) {
            p.save();
            if (alpha < 0.999)
                p.setOpacity(p.opacity() * alpha);
            drawShape(p, m_activeShape);
            p.restore();
        }
    }
    if (m_hasActiveStroke && !m_activeStroke.points.isEmpty()) {
        const double alpha = layerOpacityFor(m_activeStroke.layerId);
        if (alpha > 0.0) {
            p.save();
            if (alpha < 0.999)
                p.setOpacity(p.opacity() * alpha);
            drawStroke(p, m_activeStroke, lightHlBg);
            p.restore();
        }
    }
    p.restore();
}

void CanvasWidget::renderWorldLaser(QPainter& p, const QRectF& worldRect, const QRectF& targetRect) const {
    if (m_laserLines.isEmpty() || worldRect.isEmpty() || targetRect.isEmpty())
        return;
    const double scale = targetRect.width() / worldRect.width();
    p.save();
    p.setClipRect(targetRect, Qt::IntersectClip);
    p.translate(targetRect.topLeft());
    p.scale(scale, scale);
    p.translate(-worldRect.topLeft());
    drawLaser(p, scale);
    p.restore();
}

void CanvasWidget::stopShapePulse() {
    if (!m_shapePulseAnimation)
        return;
    m_shapePulseAnimation->stop();
    if (m_shapePulseAlpha > 0.0) {
        m_shapePulseAlpha = 0.0;
        update(shapePulseRect());
    }
}

} // namespace finily
