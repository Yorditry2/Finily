// Recortar una imagen: un marco sobre ella que se estira por los bordes o se mueve entero.

#include "CanvasWidget.h"
#include "engine/GeometryEngine.h"

#include <QPainter>
#include <QPainterPath>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <utility>

namespace finily {
namespace {

enum Edge { Left = 1, Top = 2, Right = 4, Bottom = 8, Whole = 15 };

QTransform turned(const ImageItem& img) {
    const QPointF c = img.rect.center();
    QTransform t;
    t.translate(c.x(), c.y());
    t.rotate(img.rotationDeg);
    t.translate(-c.x(), -c.y());
    return t;
}

} // namespace

const ImageItem* CanvasWidget::croppingImage() const {
    if (!isCroppingImage())
        return nullptr;
    const auto& images = m_doc.images();
    const auto it = std::find_if(images.cbegin(), images.cend(), [this](const ImageItem& i) { return i.id == m_cropImageId; });
    return it == images.cend() ? nullptr : &*it;
}

void CanvasWidget::startImageCrop() {
    const auto img = selectedImage();
    if (!img || img->locked)
        return;
    m_cropImageId = img->id;
    m_cropRect = img->rect;
    update();
    emit stateChanged();
}

void CanvasWidget::beginCropDrag(const QPointF& world) {
    const ImageItem* img = croppingImage();
    if (!img) {
        m_cropImageId.clear();
        return;
    }
    const double reach = 18.0 / std::max(0.05, m_doc.viewport().zoom);
    const QPointF at = turned(*img).inverted().map(world);
    if (!m_cropRect.adjusted(-reach, -reach, reach, reach).contains(at)) {
        finishImageCrop(true); // tocar fuera es dar por bueno el recorte
        return;
    }
    // En un marco pequeño queda sitio en medio para moverlo.
    const double rx = std::min(reach, m_cropRect.width() / 3.0), ry = std::min(reach, m_cropRect.height() / 3.0);
    m_cropEdges = (at.x() < m_cropRect.left() + rx ? Left : at.x() > m_cropRect.right() - rx ? Right : 0)
        | (at.y() < m_cropRect.top() + ry ? Top : at.y() > m_cropRect.bottom() - ry ? Bottom : 0);
    if (!m_cropEdges)
        m_cropEdges = Whole;
    m_cropGrab = at;
    m_cropRectStart = m_cropRect;
    m_mode = InteractionMode::ImageCrop;
}

void CanvasWidget::moveCropDrag(const QPointF& world) {
    const ImageItem* img = croppingImage();
    if (!img)
        return;
    const QRectF all = img->rect;
    const QPointF by = turned(*img).inverted().map(world) - m_cropGrab;
    QRectF r = m_cropRectStart;
    if (m_cropEdges == Whole) {
        r.moveTo(std::clamp(r.left() + by.x(), all.left(), all.right() - r.width()),
                 std::clamp(r.top() + by.y(), all.top(), all.bottom() - r.height()));
    } else {
        const double least = 24.0 / std::max(0.05, m_doc.viewport().zoom);
        const double w = std::min(least, r.width()), h = std::min(least, r.height());
        if (m_cropEdges & Left)
            r.setLeft(std::clamp(r.left() + by.x(), all.left(), r.right() - w));
        if (m_cropEdges & Right)
            r.setRight(std::clamp(r.right() + by.x(), r.left() + w, all.right()));
        if (m_cropEdges & Top)
            r.setTop(std::clamp(r.top() + by.y(), all.top(), r.bottom() - h));
        if (m_cropEdges & Bottom)
            r.setBottom(std::clamp(r.bottom() + by.y(), r.top() + h, all.bottom()));
    }
    m_cropRect = r;
    update();
}

void CanvasWidget::finishImageCrop(bool apply) {
    const QString id = std::exchange(m_cropImageId, {});
    if (id.isEmpty())
        return;
    // Se guarda antes de tomar las imágenes para editarlas: si no, compartirían datos con el paso de deshacer.
    const DocumentSnapshot before = currentSnapshot();
    for (ImageItem& img : m_doc.images()) {
        if (img.id != id || !apply)
            continue;
        const int iw = img.image.width(), ih = img.image.height();
        const double sx = iw / img.rect.width(), sy = ih / img.rect.height();
        // Volteada, lo que se ve a la izquierda es el lado derecho de la imagen.
        const double left = img.flippedH ? img.rect.right() - m_cropRect.right() : m_cropRect.left() - img.rect.left();
        const QRect px = QRect(QPoint(int(std::lround(left * sx)), int(std::lround((m_cropRect.top() - img.rect.top()) * sy))),
                               QSize(std::max(1, int(std::lround(m_cropRect.width() * sx))),
                                     std::max(1, int(std::lround(m_cropRect.height() * sy)))))
                             .intersected(img.image.rect());
        if (px.isEmpty() || px == img.image.rect())
            break;
        const QPointF center = turned(img).map(m_cropRect.center()); // girada, sigue en su sitio
        pushUndoSnapshot(before);
        img.image = img.image.copy(px);
        img.rect = QRectF(center - QPointF(m_cropRect.width(), m_cropRect.height()) * 0.5, m_cropRect.size());
        // Qt no puede reescribir GIF/WebP: al recortar, la imagen se queda quieta.
        img.animatedBytes.clear();
        img.animatedPaused = false;
        if (hasLassoSelection())
            m_lassoBounds = lassoSelectionBounds();
        saveAutosave();
        break;
    }
    invalidateStaticCache();
    update();
    emit stateChanged();
}

void CanvasWidget::drawImageCrop(QPainter& p, double zoom) const {
    const ImageItem* img = croppingImage();
    if (!img)
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setTransform(turned(*img), true);
    QPainterPath outside;
    outside.addRect(img->rect);
    outside.addRect(m_cropRect);
    p.fillPath(outside, QColor(0, 0, 0, 140));

    p.setBrush(Qt::NoBrush);
    if (m_mode == InteractionMode::ImageCrop) { // los tercios ayudan a encuadrar
        p.setPen(QPen(QColor(255, 255, 255, 110), 1.0 / zoom));
        for (const double t : {1.0 / 3.0, 2.0 / 3.0}) {
            const double x = m_cropRect.left() + m_cropRect.width() * t, y = m_cropRect.top() + m_cropRect.height() * t;
            p.drawLine(QPointF(x, m_cropRect.top()), QPointF(x, m_cropRect.bottom()));
            p.drawLine(QPointF(m_cropRect.left(), y), QPointF(m_cropRect.right(), y));
        }
    }
    p.setPen(QPen(kMarkBlue, 1.5 / zoom));
    p.drawRect(m_cropRect);

    // Esquinas en ángulo y una rayita en cada lado: de ahí se tira.
    const double arm = std::min({18.0 / zoom, m_cropRect.width() / 3.0, m_cropRect.height() / 3.0});
    QPainterPath grips;
    const auto line = [&grips](const QPointF& a, const QPointF& b) { grips.moveTo(a); grips.lineTo(b); };
    for (const double x : {m_cropRect.left(), m_cropRect.right()}) {
        const double in = x == m_cropRect.left() ? arm : -arm;
        line({x, m_cropRect.center().y() - arm * 0.5}, {x, m_cropRect.center().y() + arm * 0.5});
        for (const double y : {m_cropRect.top(), m_cropRect.bottom()}) {
            line({x + in, y}, {x, y});
            grips.lineTo(QPointF(x, y + (y == m_cropRect.top() ? arm : -arm)));
        }
    }
    for (const double y : {m_cropRect.top(), m_cropRect.bottom()})
        line({m_cropRect.center().x() - arm * 0.5, y}, {m_cropRect.center().x() + arm * 0.5, y});
    p.strokePath(grips, QPen(kMarkBlue, 7.0 / zoom, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.strokePath(grips, QPen(Qt::white, 4.0 / zoom, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.restore();
}

} // namespace finily
