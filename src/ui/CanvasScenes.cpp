// Escenas: partes de la página guardadas para llevar la clase de una a otra. Con los alumnos mirando viajan juntas su
// vista y la del profesor; «Siguiente» saca lo que falta de la escena y después pasa a la próxima.

#include "core/Utils.h"
#include "ui/CanvasWidget.h"
#include "ui/editor/EditorTheme.h"

#include <QPainter>

#include <algorithm>
#include <utility>

namespace finily {

// Lo que dejan libre las barras: ahí se encaja la escena.
QRectF CanvasWidget::freeArea() const {
    const QRectF all(rect());
    const SheetMargins bars = tabletUi() ? sheetMargins() : SheetMargins{16.0, 84.0, 64.0};
    const QRectF free = all.adjusted(bars.side, bars.top, -bars.side, -bars.bottom);
    return free.width() > 100.0 && free.height() > 100.0 ? free : all;
}

QRectF CanvasWidget::freeAreaIn(const Viewport& vp) const {
    const QRectF free = freeArea();
    return {(free.left() - vp.x) / vp.zoom, (free.top() - vp.y) / vp.zoom, free.width() / vp.zoom, free.height() / vp.zoom};
}

Viewport CanvasWidget::viewportShowing(const QRectF& world) const {
    const QRectF free = freeArea();
    const double zoom = std::clamp(std::min(free.width() / world.width(), free.height() / world.height()), 0.2, 20.0);
    return {free.center().x() - world.center().x() * zoom, free.center().y() - world.center().y() * zoom, zoom};
}

void CanvasWidget::travelTo(const Viewport& wanted) {
    m_zoomAnimation->stop();
    clearPenCursor();
    m_zoomStart = m_doc.viewport();
    m_doc.viewport() = wanted; // hasta donde deje la hoja
    clampFiniteViewport();
    m_zoomTarget = std::exchange(m_doc.viewport(), m_zoomStart);
    m_travel = CameraTravel(freeAreaIn(m_zoomStart), freeAreaIn(m_zoomTarget));
    m_zoomAnimation->setDuration(int(m_travel->ms()));
    m_zoomAnimation->setEasingCurve(QEasingCurve::Linear); // el viaje ya lleva su ritmo
    m_zoomAnimation->start();
}

void CanvasWidget::showTravel(double t) {
    m_doc.viewport() = t >= 1.0 ? m_zoomTarget : viewportShowing(m_travel->at(t));
    emit viewportChanged(m_doc.viewport().zoom);
    if (t >= 1.0) {
        invalidateStaticCache();
    } else {
        m_zooming = true;
        update();
    }
}

QRectF CanvasWidget::settledSheetWorldRect() const {
    if (hasFiniteSheet() || !m_travel || m_zoomAnimation->state() != QAbstractAnimation::Running)
        return currentSheetWorldRect();
    const Viewport& vp = m_zoomTarget;
    return {-vp.x / vp.zoom, -vp.y / vp.zoom, width() / vp.zoom, height() / vp.zoom};
}

bool CanvasWidget::isPickingScenes() const {
    return m_preparingScenes && (!m_audienceWatching || m_audienceFrozen);
}

void CanvasWidget::setPreparingScenes(bool on) {
    if (m_preparingScenes == on)
        return;
    if (on)
        setPreparingSteps(false);
    m_preparingScenes = on;
    m_sceneFocus = -1;
    m_zoomGrip = ZoomGrip::None;
    clearSelection();
    invalidateStaticCache();
    updateCursorShape();
    update();
    emit stateChanged();
}

int CanvasWidget::focusedScene() const {
    return isPickingScenes() && m_sceneFocus < scenes().size() ? m_sceneFocus : -1;
}

// Un solo cambio que se puede deshacer. La escena en la que se está y la que toca siguen siendo las mismas.
void CanvasWidget::changeScenes(const QVector<QRectF>& to, int focus) {
    const QVector<QRectF> before = scenes();
    const auto now = [&](int i) { return i >= 0 && i < before.size() ? int(to.indexOf(before.at(i))) : -1; };
    pushUndoSnapshot(currentSnapshot());
    m_doc.currentPage().scenes = to;
    m_scene = now(m_scene);
    if (m_sceneNext < before.size())
        m_sceneNext = now(m_sceneNext) >= 0 ? now(m_sceneNext) : std::min(m_sceneNext, int(to.size()));
    else if (to.size() < before.size())
        m_sceneNext = int(to.size());
    m_sceneFocus = focus;
    saveAutosave();
    update();
    emit scenesChanged();
    emit stateChanged();
}

void CanvasWidget::addSceneFromView() {
    if (m_mode != InteractionMode::None)
        return;
    QRectF view = freeAreaIn(m_doc.viewport());
    if (hasFiniteSheet())
        view = view.intersected(currentSheetWorldRect());
    if (!view.isEmpty())
        changeScenes(scenes() + QVector<QRectF>{framed(view)}, int(scenes().size()));
}

void CanvasWidget::finishSceneMark(const QPointF& world) {
    if (pointDistance(world, m_pickFrom) * m_doc.viewport().zoom >= 6.0) {
        changeScenes(scenes() + QVector<QRectF>{framed(markedArea(world))}, int(scenes().size()));
        return;
    }
    // Un toque elige la escena que hay ahí; si hay varias, la más pequeña.
    int found = -1;
    for (int i = 0; i < scenes().size(); ++i)
        if (scenes().at(i).contains(world) && (found < 0 || scenes().at(i).width() < scenes().at(found).width()))
            found = i;
    m_sceneFocus = found;
    update();
    emit scenesChanged();
}

// Tras mover o agrandar el marco: el cambio ya está hecho, falta poder deshacerlo.
void CanvasWidget::finishSceneDrag(int index) {
    if (scenes().at(index) == m_zoomBefore)
        return;
    DocumentSnapshot before = currentSnapshot();
    before.scenes[index] = m_zoomBefore;
    pushUndoSnapshot(before);
    saveAutosave();
    emit scenesChanged();
    emit stateChanged();
}

void CanvasWidget::removeScene(int index) {
    if (m_mode != InteractionMode::None || index < 0 || index >= scenes().size())
        return;
    QVector<QRectF> left = scenes();
    left.removeAt(index);
    changeScenes(left, -1);
}

void CanvasWidget::moveScene(int from, int to) {
    QVector<QRectF> order = scenes();
    if (m_mode != InteractionMode::None || from < 0 || to < 0 || from >= order.size() || to >= order.size() || from == to)
        return;
    order.move(from, to);
    changeScenes(order, to);
}

bool CanvasWidget::goToScene(int index) {
    if (m_mode != InteractionMode::None || index >= scenes().size())
        return false;
    finishTextEditor(true);
    const int left = m_scene;
    if (m_audienceWatching) {
        m_scene = std::max(-1, index);
        if (index >= 0)
            m_sceneNext = index + 1;
        else if (left >= 0) // al volver de la hoja entera sigue donde iba
            m_sceneNext = hasPendingIn(left) ? left : left + 1;
        m_audienceZoom = index >= 0 ? scenes().at(index) : QRectF();
        m_markingZoom = false;
        m_zoomGrip = ZoomGrip::None;
        updateCursorShape();
    }
    m_sceneFocus = isPickingScenes() ? index : -1;
    travelTo(index >= 0 ? viewportShowing(framed(scenes().at(index))) : wholeViewport());
    if (m_audienceWatching)
        emit audienceZoomChanged();
    emit scenesChanged();
    emit stateChanged();
    return true;
}

// Un paso es de la primera escena que lo enseña; fuera de todas, de la hoja entera (-1).
int CanvasWidget::sceneOf(const QRectF& bounds) const {
    for (int i = 0; i < scenes().size(); ++i)
        if (framed(scenes().at(i)).contains(bounds.center()))
            return i;
    return -1;
}

bool CanvasWidget::hasPendingIn(int scene) const {
    const auto all = pageSteps();
    for (auto it = all.cbegin(); it != all.cend(); ++it)
        if (isStepPending(it.key()) && sceneOf(it.value()) == scene)
            return true;
    return false;
}

// En una página con escenas. Con la hoja entera salen primero los pasos sueltos que van antes que los de las escenas;
// luego, escena a escena, lo suyo; y al final lo que haya quedado, donde esté.
bool CanvasWidget::nextInScenes() {
    if (m_mode != InteractionMode::None)
        return true; // a medio trazo no se mueve la hoja
    const int count = int(scenes().size());
    m_sceneNext = std::clamp(m_sceneNext, 0, count);
    const auto all = pageSteps();
    int firstInside = 0; // el primer paso que está en alguna escena
    for (auto it = all.cbegin(); it != all.cend() && firstInside == 0; ++it)
        if (sceneOf(it.value()) >= 0)
            firstInside = it.key();
    int left = 0;
    for (auto it = all.cbegin(); it != all.cend(); ++it) {
        if (!isStepPending(it.key()))
            continue;
        const int where = sceneOf(it.value());
        if (where == m_scene && (where >= 0 || firstInside == 0 || it.key() < firstInside)) {
            showStep(it.key());
            return true;
        }
        if (left == 0)
            left = it.key();
    }
    if (m_sceneNext < count) {
        goToScene(m_sceneNext);
        return true;
    }
    if (left == 0)
        return false;
    if (const int where = sceneOf(all.value(left)); where != m_scene) {
        goToScene(where);
        m_sceneNext = count; // las demás ya se vieron
    }
    showStep(left);
    return true;
}

bool CanvasWidget::previousInScenes() {
    if (m_mode != InteractionMode::None)
        return true;
    const PageData& page = std::as_const(m_doc).currentPage();
    const int last = page.shownRun == m_audienceRun && !page.shownSteps.isEmpty() ? page.shownSteps.last() : 0;
    if (last > 0 && sceneOf(pageSteps().value(last)) == m_scene)
        return hideLastShown();
    if (m_scene >= 0) {
        const int back = m_scene - 1;
        goToScene(back);
        m_sceneNext = back + 1;
        return true;
    }
    if (const int back = std::min(m_sceneNext, int(scenes().size())) - 1; back >= 0)
        return goToScene(back);
    return last > 0 && hideLastShown();
}

// Dónde está cada escena, al prepararlas. La elegida lleva el marco con asas de siempre.
void CanvasWidget::drawScenes(QPainter& p) const {
    if (!isPickingScenes())
        return;
    p.save();
    p.resetTransform();
    p.setClipping(false);
    p.setRenderHint(QPainter::Antialiasing);
    p.setFont(editorTabularFont(12.0, QFont::DemiBold));
    for (int i = 0; i < scenes().size(); ++i) {
        const QRectF area = framed(scenes().at(i));
        const QRectF r(worldToScreen(area.topLeft()), worldToScreen(area.bottomRight()));
        if (i != focusedScene()) {
            p.setPen(QPen(kMarkBlue, 1.5, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawRect(r);
        }
        const QRectF badge(r.topLeft() + QPointF(10.0, 10.0), QSizeF(22.0, 22.0));
        p.setPen(Qt::NoPen);
        p.setBrush(kMarkBlue);
        p.drawEllipse(badge);
        p.setPen(Qt::white);
        p.drawText(badge, Qt::AlignCenter, QString::number(i + 1));
    }
    p.restore();
}

} // namespace finily
