// Pasos de una clase: qué se guarda para mostrar después y cómo va apareciendo a los alumnos.
// Solo cuentan con la vista de alumnos abierta; el profesor ve siempre todo, tenue lo que falta.

#include "engine/GeometryEngine.h"
#include "engine/GeometryInternal.h"
#include "engine/InkEngine.h"
#include "engine/TextEngine.h"
#include "ui/CanvasWidget.h"
#include "ui/editor/EditorTheme.h"

#include <QPainter>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <tuple>
#include <vector>

namespace finily {

namespace {

double inkLength(const Stroke& s) {
    double length = 0.0;
    for (qsizetype i = 1; i < s.points.size(); ++i)
        length += std::hypot(s.points[i].x - s.points[i - 1].x, s.points[i].y - s.points[i - 1].y);
    return length;
}

// El trazo hasta donde habría llegado la mano tras recorrer `length`.
Stroke inkUpTo(const Stroke& s, double length) {
    if (!s.contours.isEmpty())
        return s; // un resaltado recortado ya no guarda el recorrido de la mano
    Stroke part = s;
    part.cachedPath = {};
    part.cachedShapeHash = 0;
    for (qsizetype i = 1; i < s.points.size(); ++i) {
        const StrokePoint& a = s.points[i - 1];
        const StrokePoint& b = s.points[i];
        const double leg = std::hypot(b.x - a.x, b.y - a.y);
        if (leg < length) {
            length -= leg;
            continue;
        }
        const double t = leg > 0.0 ? length / leg : 0.0;
        part.points.resize(i + 1);
        part.points[i].x = a.x + (b.x - a.x) * t;
        part.points[i].y = a.y + (b.y - a.y) * t;
        break;
    }
    part.bounds = computeBounds(part.points, strokeBoundsPadding(part));
    return part;
}

// Lo que cuesta escribirlo, en letras. Una fórmula se mide por su ancho: su código es más largo que ella.
double letterCount(const TextItem& t) {
    return t.isLatex ? std::max(1.0, t.bounds.width() / (std::max(1.0, t.fontSize) * 0.45)) : double(t.text.size());
}

bool insideAngle(const ShapeItem& s, const QPointF& at) {
    if ((s.kind != ShapeKind::AngleMarker && s.kind != ShapeKind::Sector) || s.vertices.size() < 3)
        return false;
    QPolygonF wedge = geometry_detail::shapePath(s).toSubpathPolygons().value(0);
    wedge.append(s.vertices[0]);
    return wedge.containsPoint(at, Qt::OddEvenFill);
}

// El número va sobre la propia figura; en la esquina de un triángulo quedaría en el aire.
QPointF badgeSpot(const ShapeItem& s, const QRectF& bounds) {
    const bool sided = s.kind == ShapeKind::Line || s.kind == ShapeKind::Triangle || s.kind == ShapeKind::Polyline;
    return sided && s.vertices.size() >= 2 ? (s.vertices[0] + s.vertices[1]) / 2.0 : bounds.topLeft();
}

} // namespace

template <class Visit>
void CanvasWidget::forEachItem(Visit visit) const {
    for (const auto& image : m_doc.images())
        visit(image, image.rect);
    for (const auto& shape : m_doc.shapes())
        visit(shape, shape.bounds);
    for (const auto& stroke : m_doc.strokes())
        visit(stroke, stroke.bounds);
    for (const auto& text : m_doc.texts())
        visit(text, text.bounds);
}

QMap<int, QRectF> CanvasWidget::pageSteps() const {
    QMap<int, QRectF> steps;
    forEachItem([&](const auto& item, const QRectF& bounds) {
        if (item.step > 0)
            steps[item.step] |= bounds;
    });
    return steps;
}

bool CanvasWidget::isStepPending(int step) const {
    if (step <= 0 || !m_audienceWatching)
        return false;
    const PageData& page = m_doc.currentPage();
    return page.shownRun != m_audienceRun || !page.shownSteps.contains(step);
}

void CanvasWidget::setAudienceWatching(bool on) {
    if (m_audienceWatching == on)
        return;
    m_audienceWatching = on;
    m_audienceFrozen = false;
    m_audienceZoom = {};
    m_scene = -1;
    m_sceneNext = 0;
    m_markingZoom = false;
    m_focusStep = 0; // lo señalado al preparar no se les enciende al empezar
    m_lastZoomWidth = 0.0;
    m_zoomGrip = ZoomGrip::None;
    updateCursorShape();
    static int runs = 0;
    if (on)
        m_audienceRun = ++runs; // cada clase empieza con todo por mostrar
    invalidateStaticCache();
    if (on && !scenes().isEmpty())
        travelTo(wholeViewport()); // la clase empieza con la hoja entera, también para el profesor
    if (!on && m_tool == ToolType::Show)
        setTool(m_lastWriteTool);
    emit stepsChanged();
    emit stateChanged(); // la barra pone o quita Mostrar
}

void CanvasWidget::setPlayingHere(bool on) {
    if (m_playingHere == on)
        return;
    m_playingHere = on;
    if (on && (m_tool == ToolType::Select || m_tool == ToolType::Lasso))
        setTool(m_lastWriteTool); // se venía de preparar con la flecha
    const bool moved = m_scene >= 0;
    setAudienceWatching(on);
    if (!on && moved)
        travelTo(wholeViewport());
}

void CanvasWidget::setAudienceFrozen(bool on) {
    m_audienceFrozen = on;
    m_focusStep = 0; // tampoco lo que se señaló durante la pausa
    update();
}

void CanvasWidget::toggleAudienceZoom() {
    if (!m_audienceWatching || m_mode != InteractionMode::None)
        return;
    if (m_scene >= 0) {
        goToScene(-1);
        return;
    }
    m_markingZoom = !isAudienceZoomOn();
    m_audienceZoom = {};
    m_zoomGrip = ZoomGrip::None;
    updateCursorShape();
    update();
    if (!m_markingZoom)
        emit audienceZoomChanged();
    emit stateChanged();
}

// Con un toque sin arrastrar, el marco sale ahí, a la mitad de lo que se ve o como quedó la última vez.
QRectF CanvasWidget::markedArea(const QPointF& world) const {
    QRectF area = QRectF(m_pickFrom, world).normalized();
    const QPointF center = area.center();
    double wide = std::max({area.width(), area.height() * m_audienceAspect, currentSheetWorldRect().width() / 8.0});
    if (pointDistance(world, m_pickFrom) * m_doc.viewport().zoom < 6.0)
        wide = m_lastZoomWidth > 0.0 ? m_lastZoomWidth : std::min(width() / m_doc.viewport().zoom, currentSheetWorldRect().width()) / 2.0;
    area.setSize({wide, wide / m_audienceAspect});
    area.moveCenter(center);
    return area;
}

void CanvasWidget::finishZoomMark(const QPointF& world) {
    m_audienceZoom = framed(markedArea(world));
    m_markingZoom = false;
    m_lastZoomWidth = m_audienceZoom.width();
    updateCursorShape();
    update();
    emit audienceZoomChanged();
    emit stateChanged();
}

// El asa de mover va en el borde de arriba; si queda bajo las barras, en el de abajo.
QPointF CanvasWidget::zoomGripSpot(ZoomGrip grip) const {
    const QRectF zoom = gripFrame();
    const QRectF r(worldToScreen(zoom.topLeft()), worldToScreen(zoom.bottomRight()));
    switch (grip) {
    case ZoomGrip::TopLeft: return r.topLeft();
    case ZoomGrip::TopRight: return r.topRight();
    case ZoomGrip::BottomRight: return r.bottomRight();
    case ZoomGrip::BottomLeft: return r.bottomLeft();
    default: break;
    }
    constexpr double kBars = 80.0;
    const double y = r.top() >= kBars ? r.top() : std::clamp(r.bottom(), kBars, std::max(kBars, height() - kBars));
    return {std::clamp(r.center().x(), kBars, std::max(kBars, width() - kBars)), y};
}

CanvasWidget::ZoomGrip CanvasWidget::zoomGripAt(const QPointF& screen) const {
    if (gripFrame().isEmpty() || (m_scene >= 0 && focusedScene() < 0)) // en una escena se escribe: sin asas en medio
        return ZoomGrip::None;
    const QPointF move = screen - zoomGripSpot(ZoomGrip::Move);
    if (std::abs(move.x()) <= 32.0 && std::abs(move.y()) <= 18.0)
        return ZoomGrip::Move;
    for (const ZoomGrip corner : {ZoomGrip::TopLeft, ZoomGrip::TopRight, ZoomGrip::BottomRight, ZoomGrip::BottomLeft})
        if (pointDistance(screen, zoomGripSpot(corner)) <= 18.0)
            return corner;
    return ZoomGrip::None;
}

// Las esquinas agrandan sin perder la forma de la ventana de los alumnos. Como mucho ocho veces: más serían líneas gordas.
void CanvasWidget::dragAudienceZoom(const QPointF& world) {
    const QPointF moved = world - m_zoomGripFrom;
    QRectF area = m_zoomBefore;
    if (m_zoomGrip == ZoomGrip::Move) {
        area.translate(moved);
    } else {
        const bool left = m_zoomGrip == ZoomGrip::TopLeft || m_zoomGrip == ZoomGrip::BottomLeft;
        const bool top = m_zoomGrip == ZoomGrip::TopLeft || m_zoomGrip == ZoomGrip::TopRight;
        const double dx = left ? -moved.x() : moved.x(), dy = (top ? -moved.y() : moved.y()) * m_audienceAspect;
        const double wide = std::max(area.width() + (std::abs(dx) > std::abs(dy) ? dx : dy), currentSheetWorldRect().width() / 8.0);
        const QSizeF size(wide, wide / m_audienceAspect);
        area = QRectF(QPointF(left ? area.right() - size.width() : area.left(), top ? area.bottom() - size.height() : area.top()), size);
    }
    if (const int scene = focusedScene(); scene >= 0)
        m_doc.currentPage().scenes[scene] = framed(area);
    else
        m_audienceZoom = framed(area);
    update();
}

QRectF CanvasWidget::audienceZoom() const {
    return m_audienceZoom.isEmpty() ? QRectF() : framed(m_audienceZoom);
}

QRectF CanvasWidget::gripFrame() const {
    const int scene = focusedScene();
    return scene >= 0 ? framed(scenes().at(scene)) : audienceZoom();
}

QRectF CanvasWidget::framed(QRectF area) const {
    const QPointF center = area.center();
    area.setSize({std::max(area.width(), area.height() * m_audienceAspect), std::max(area.height(), area.width() / m_audienceAspect)});
    area.moveCenter(center);
    if (!hasFiniteSheet())
        return area;
    const QRectF sheet = currentSheetWorldRect();
    area.setSize(area.size().boundedTo(sheet.size()));
    area.moveCenter(center);
    area.moveLeft(std::clamp(area.left(), sheet.left(), sheet.right() - area.width()));
    area.moveTop(std::clamp(area.top(), sheet.top(), sheet.bottom() - area.height()));
    return area;
}

bool CanvasWidget::selectionHasStep() const {
    const auto ids = selectedItemIds();
    bool found = false;
    forEachItem([&](const auto& item, const QRectF&) { found = found || (item.step > 0 && ids.contains(item.id)); });
    return found;
}

// Un solo cambio que se puede deshacer. `stepOf` da el paso nuevo de cada elemento.
template <class StepOf>
void CanvasWidget::assignSteps(StepOf stepOf) {
    pushUndoSnapshot(currentSnapshot());
    const auto assign = [&](auto& items) {
        for (auto& item : items)
            item.step = stepOf(item);
    };
    assign(m_doc.strokes());
    assign(m_doc.shapes());
    assign(m_doc.texts());
    assign(m_doc.images());
    invalidateStaticCache();
    saveAutosave();
    emit stepsChanged();
    emit stateChanged();
}

void CanvasWidget::toggleSelectionStep() {
    const auto ids = selectedItemIds();
    if (m_mode != InteractionMode::None || ids.isEmpty())
        return;
    const auto steps = pageSteps();
    const int step = selectionHasStep() ? 0 : (steps.isEmpty() ? 1 : steps.lastKey() + 1);
    assignSteps([&](const auto& item) { return ids.contains(item.id) ? step : item.step; });
}

QVector<CanvasWidget::StepInfo> CanvasWidget::steps() const {
    QVector<StepInfo> list;
    const auto steps = pageSteps();
    for (auto it = steps.cbegin(); it != steps.cend(); ++it)
        list.append({it.key(), it.value()});
    return list;
}

void CanvasWidget::renumberSteps(const QHash<int, int>& to) {
    PageData& page = m_doc.currentPage(); // lo ya mostrado sigue mostrado con su número nuevo
    QVector<int> shown;
    for (const int step : std::as_const(page.shownSteps))
        if (const int now = to.value(step, step); !shown.contains(now))
            shown.append(now);
    page.shownSteps = shown;
    m_focusStep = to.value(m_focusStep, m_focusStep);
    assignSteps([&](const auto& item) { return to.value(item.step, item.step); });
}

void CanvasWidget::moveStep(int from, int to) {
    auto order = pageSteps().keys();
    if (from < 0 || to < 0 || from >= order.size() || to >= order.size() || from == to)
        return;
    order.move(from, to);
    QHash<int, int> now;
    for (int i = 0; i < order.size(); ++i)
        now.insert(order.at(i), i + 1);
    renumberSteps(now);
}

void CanvasWidget::joinStep(int index) {
    const auto order = pageSteps().keys();
    if (index > 0 && index < order.size())
        renumberSteps({{order.at(index), order.at(index - 1)}});
}

// Lo que hay en la página, por partes y en el orden en que se hizo. Lo escrito a mano va por renglones; cada figura o
// texto, aparte. Entre una figura y un renglón no se sabe qué fue antes: primero lo de arriba y, a la par, la figura.
QVector<QSet<QString>> CanvasWidget::madeInOrder() const {
    struct Part {
        QSet<QString> ids;
        QRectF area;
        QString group;
    };
    const auto usable = [&](const auto& item) { return item.step == 0 && isLayerVisible(item.layerId); };

    std::vector<double> heights;
    for (const auto& s : m_doc.strokes())
        if (usable(s))
            heights.push_back(s.bounds.height());
    double letter = 1.0;
    if (!heights.empty()) {
        std::nth_element(heights.begin(), heights.begin() + heights.size() / 2, heights.end());
        letter = std::max(1.0, heights[heights.size() / 2]);
    }

    QVector<Part> parts;
    const auto joinGroup = [](QVector<Part>& to, const auto& item, const QRectF& bounds) {
        if (item.groupId.isEmpty())
            return false;
        for (Part& part : to)
            if (part.group == item.groupId) {
                part.ids.insert(item.id);
                part.area |= bounds;
                return true;
            }
        return false;
    };
    // Detrás de lo anterior de su clase, y antes de lo que le quede claramente debajo. Lo que se toca es una
    // sola figura: un renglón no se cuela entre sus partes.
    const auto merge = [&](const QVector<Part>& made) {
        QVector<QRectF> figures;
        for (const Part& part : std::as_const(parts)) {
            QRectF whole = part.area;
            for (qsizetype i = 0; i < figures.size();) {
                if (!figures[i].intersects(whole)) {
                    ++i;
                    continue;
                }
                whole |= figures.takeAt(i);
                i = 0;
            }
            figures.append(whole);
        }
        const auto topOf = [&](const Part& part) {
            for (const QRectF& figure : std::as_const(figures))
                if (figure.contains(part.area))
                    return figure.top();
            return part.area.top();
        };
        qsizetype at = 0;
        for (const Part& part : made) {
            qsizetype after = parts.size();
            while (after > at && topOf(parts[after - 1]) > part.area.bottom() + letter * 1.5)
                --after;
            parts.insert(after, part);
            at = after + 1;
        }
    };
    const auto each = [&](const auto& items, const auto& boundsOf, const auto& skip) {
        QVector<Part> made;
        for (const auto& item : items)
            if (usable(item) && !item.baseLayer && !skip(item) && !joinGroup(parts, item, boundsOf(item))
                && !joinGroup(made, item, boundsOf(item)))
                made.append({{item.id}, boundsOf(item), item.groupId});
        merge(made);
    };
    const auto bounds = [](const auto& item) { return item.bounds; };
    const auto none = [](const auto&) { return false; };
    each(m_doc.images(), [](const ImageItem& i) { return i.rect; }, [](const ImageItem& i) { return i.isPdfPage; });
    // Los sombreados se guardan debajo de todo, pero se hacen después de lo que rellenan.
    const auto isShade = [](const ShapeItem& s) { return s.kind == ShapeKind::ShadedRegion; };
    each(m_doc.shapes(), bounds, isShade);
    each(m_doc.shapes(), bounds, std::not_fn(isShade));
    each(m_doc.texts(), bounds, none);

    QVector<Part> lines;
    for (const auto& s : m_doc.strokes()) {
        if (!usable(s) || joinGroup(parts, s, s.bounds) || joinGroup(lines, s, s.bounds))
            continue;
        qsizetype line = lines.size() - 1;
        const QRectF near = s.bounds.adjusted(-letter * 3.0, -letter * 0.5, letter * 3.0, letter * 0.5);
        if (line >= 0 && !near.intersects(lines[line].area)) // una tilde o un arreglo vuelve a su renglón
            for (--line; line >= 0 && !lines[line].area.contains(s.bounds.center());)
                --line;
        if (line < 0) {
            lines.append({{s.id}, s.bounds, s.groupId});
        } else {
            lines[line].ids.insert(s.id);
            lines[line].area |= s.bounds;
        }
    }
    // Un punto suelto suele ser un roce del lápiz: no gasta un paso.
    lines.removeIf([&](const Part& part) { return std::max(part.area.width(), part.area.height()) < letter * 0.4; });
    merge(lines);

    QVector<QSet<QString>> order;
    for (const Part& part : std::as_const(parts))
        order.append(part.ids);
    return order;
}

bool CanvasWidget::canOrderSteps() const {
    return isPickingSteps() && pageSteps().isEmpty() && !madeInOrder().isEmpty();
}

void CanvasWidget::orderStepsAsMade() {
    if (m_mode != InteractionMode::None || !canOrderSteps())
        return;
    QHash<QString, int> steps;
    int step = 0;
    for (const auto& ids : madeInOrder()) {
        ++step;
        for (const QString& id : ids)
            steps.insert(id, step);
    }
    m_focusStep = 0;
    assignSteps([&](const auto& item) { return steps.value(item.id, item.step); });
}

void CanvasWidget::removeStep(int step) {
    if (step > 0)
        assignSteps([&](const auto& item) { return item.step == step ? 0 : item.step; });
}

void CanvasWidget::setPreparingSteps(bool on) {
    if (m_preparingSteps == on)
        return;
    if (on)
        setPreparingScenes(false);
    m_preparingSteps = on;
    m_focusStep = 0;
    clearSelection();
    invalidateStaticCache();
    update();
    emit stateChanged();
}

bool CanvasWidget::isPickingSteps() const {
    return m_preparingSteps && (!m_audienceWatching || m_audienceFrozen);
}

void CanvasWidget::focusStep(int step) {
    m_focusStep = m_focusStep == step ? 0 : step;
    invalidateStaticCache();
    update();
    emit stepFocused();
}

void CanvasWidget::finishStepPick(const QPointF& world) {
    const double zoom = std::max(0.05, m_doc.viewport().zoom);
    QSet<QString> ids, groups;
    if (pointDistance(world, m_pickFrom) * zoom < 6.0) {
        const Picked hit = itemUnder(world, [](int) { return true; });
        if (hit.step > 0) {
            focusStep(hit.step);
            return;
        }
        if (!hit.id.isEmpty())
            ids.insert(hit.id);
        if (!hit.group.isEmpty())
            groups.insert(hit.group);
    } else { // solo lo que queda entero dentro: rodear una letra no se lleva el triángulo
        const QRectF area = QRectF(m_pickFrom, world).normalized();
        const auto enclose = [&](int step, bool inside) {
            QSet<QString> found;
            forEachItem([&](const auto& item, const QRectF& bounds) {
                if (item.step == step && isLayerVisible(item.layerId) && area.contains(bounds) == inside)
                    found.insert(item.id);
            });
            return found;
        };
        ids = enclose(0, true);
        // Rodear una parte del paso señalado la saca a un paso propio.
        if (ids.isEmpty() && m_focusStep > 0 && !enclose(m_focusStep, false).isEmpty())
            ids = enclose(m_focusStep, true);
        else
            forEachItem([&](const auto& item, const QRectF&) {
                if (!item.groupId.isEmpty() && ids.contains(item.id))
                    groups.insert(item.groupId);
            });
    }
    if (ids.isEmpty()) {
        update();
        return;
    }
    const auto steps = pageSteps();
    const int next = steps.isEmpty() ? 1 : steps.lastKey() + 1;
    m_focusStep = next;
    assignSteps([&](const auto& item) {
        const bool picked = ids.contains(item.id) || (item.step == 0 && groups.contains(item.groupId));
        return picked ? next : item.step;
    });
}

// Lo que falta por mostrar bajo ese punto; si no se atinó a su línea, lo más pequeño que lo rodee.
int CanvasWidget::pendingStepAt(const QPointF& world) const {
    int step = itemUnder(world, [this](int s) { return isStepPending(s); }).step;
    if (step > 0)
        return step;
    double smallest = std::numeric_limits<double>::max();
    forEachItem([&](const auto& item, const QRectF& bounds) {
        const double area = bounds.width() * bounds.height();
        if (area < smallest && bounds.contains(world) && isStepPending(item.step) && isLayerVisible(item.layerId)) {
            smallest = area;
            step = item.step;
        }
    });
    return step;
}

void CanvasWidget::showStep(int step) {
    if (!isStepPending(step))
        return;
    PageData& page = m_doc.currentPage();
    if (page.shownRun != m_audienceRun)
        page.shownSteps.clear();
    page.shownRun = m_audienceRun;
    page.shownSteps.append(step);
    m_focusStep = 0; // lo nuevo ya llama la atención
    startAppearing(step);
    emit stepShown(step);
}

void CanvasWidget::startAppearing(int step) {
    m_appearing.clear(); // con prisa, lo de antes queda ya entero: dos cosas escribiéndose a la vez marean
    m_appearingPage = currentPageIndex();
    Appearing now{step, {}};
    if (m_travel && m_zoomAnimation->state() == QAbstractAnimation::Running) // no se escribe hasta llegar
        now.waitMs = m_zoomAnimation->duration() - m_zoomAnimation->currentTime();
    now.since.start();
    m_appearing.append(now);
    if (m_appearFrames.interval() != 16) {
        m_appearFrames.setInterval(16);
        connect(&m_appearFrames, &QTimer::timeout, this, &CanvasWidget::tickAppearing);
    }
    m_appearFrames.start();
    invalidateStaticCache();
    update();
}

void CanvasWidget::tickAppearing() {
    const bool gone = !m_audienceWatching || m_appearingPage != currentPageIndex();
    const auto over = m_appearing.removeIf([&](const Appearing& a) {
        return gone || a.done || isStepPending(a.step) || a.since.elapsed() > 12000;
    });
    if (over > 0) {
        invalidateStaticCache();
        update();
    }
    if (m_appearing.isEmpty()) {
        m_appearFrames.stop();
        return;
    }
    const auto steps = pageSteps();
    for (const Appearing& a : std::as_const(m_appearing)) {
        const QRectF b = steps.value(a.step);
        update(QRectF(worldToScreen(b.topLeft()), worldToScreen(b.bottomRight())).toAlignedRect().adjusted(-60, -60, 60, 60));
    }
}

void CanvasWidget::drawAppearing(QPainter& p) {
    if (m_appearing.isEmpty() || !m_audienceWatching || m_appearingPage != currentPageIndex())
        return;
    p.save();
    p.resetTransform();
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF screen(rect()), world(screenToWorld(screen.topLeft()), screenToWorld(screen.bottomRight()));
    for (Appearing& a : m_appearing)
        if (!isStepPending(a.step))
            a.done = renderStep(p, world, screen, a.step, a.since.elapsed() - a.waitMs);
    p.restore();
}

bool CanvasWidget::canRepeatStep(int step) const {
    return step > 0 && m_audienceWatching && !m_audienceFrozen && !isStepPending(step);
}

void CanvasWidget::repeatStep(int step) {
    if (!canRepeatStep(step))
        return;
    m_focusStep = 0;
    startAppearing(step);
    emit stepShown(step);
}

bool CanvasWidget::showNextStep() {
    if (m_audienceWatching && !scenes().isEmpty())
        return nextInScenes();
    const auto steps = pageSteps();
    for (auto it = steps.cbegin(); it != steps.cend(); ++it) {
        if (isStepPending(it.key())) {
            showStep(it.key());
            return true;
        }
    }
    return false;
}

bool CanvasWidget::hideLastStep() {
    return m_audienceWatching && !scenes().isEmpty() ? previousInScenes() : hideLastShown();
}

bool CanvasWidget::hideLastShown() {
    PageData& page = m_doc.currentPage();
    if (!m_audienceWatching || page.shownRun != m_audienceRun || page.shownSteps.isEmpty())
        return false;
    page.shownSteps.removeLast();
    invalidateStaticCache();
    emit stepsChanged();
    return true;
}

void CanvasWidget::hideAllSteps() {
    m_doc.currentPage().shownSteps.clear();
    invalidateStaticCache();
    emit stepsChanged();
    if (m_scene >= 0)
        goToScene(-1);
    m_sceneNext = 0;
}

// Lo más pequeño bajo ese punto; antes lo que aún no tiene paso, y los fondos (sombreados, imágenes) al final.
// Entre las letras de una palabra y dentro de un ángulo también vale.
CanvasWidget::Picked CanvasWidget::itemUnder(const QPointF& world,
                                             const std::function<bool(int step)>& accept) const {
    const double px = 1.0 / std::max(0.05, m_doc.viewport().zoom), reach = 10.0 * px;
    Picked best;
    auto bestRank = std::make_tuple(true, true, std::numeric_limits<double>::max());
    const auto consider = [&](const auto& item, const QRectF& bounds, bool touched, bool backdrop = false) {
        const auto rank = std::make_tuple(backdrop, item.step > 0, bounds.width() * bounds.height());
        if (touched && rank < bestRank && isLayerVisible(item.layerId)) {
            best = {item.id, item.groupId, item.step};
            bestRank = rank;
        }
    };
    const auto small = [&](const QRectF& b) {
        return std::max(b.width(), b.height()) < 70.0 * px && b.adjusted(-reach, -reach, reach, reach).contains(world);
    };
    for (const auto& s : m_doc.strokes())
        if (accept(s.step))
            consider(s, s.bounds, small(s.bounds) || hitTestStroke(s, world, reach));
    for (const auto& s : m_doc.shapes())
        if (accept(s.step))
            consider(s, s.bounds, small(s.bounds) || insideAngle(s, world) || hitTestShape(s, world, reach),
                     s.kind == ShapeKind::ShadedRegion);
    for (const auto& t : m_doc.texts())
        if (accept(t.step))
            consider(t, t.bounds, hitTestTextItem(t, world, reach));
    for (const auto& i : m_doc.images())
        if (!i.isPdfPage && accept(i.step))
            consider(i, i.rect, i.rect.contains(world), true);
    return best;
}

// Un paso apareciendo: primero se trazan las figuras, una tras otra; luego se escriben la tinta y los textos.
// Imágenes y sombreados asoman suave.
bool CanvasWidget::renderStep(QPainter& p, const QRectF& worldRect, const QRectF& targetRect, int step,
                              qint64 sinceMs) const {
    constexpr double kFadeMs = 180.0, kInkPerMs = 1.3, kLetterMs = 25.0, kCurveMs = 850.0;
    if (sinceMs < 0)
        return false; // aún no le toca
    // La mano arranca y frena; a ritmo fijo parece una máquina.
    const auto hand = [](double t) { return 0.4 * t + 0.6 * CameraTravel::eased(t); };
    double outline = 0.0, restMs = kFadeMs;
    for (const auto& s : m_doc.shapes()) {
        if (s.step != step)
            continue;
        outline += shapeInkLength(s);
        if (s.kind == ShapeKind::Axes && !s.label.trimmed().isEmpty())
            restMs = kCurveMs; // la función va recorriendo la gráfica
    }
    const double figuresMs = outline > 0.0 ? std::clamp(outline / 0.95, 350.0, 1400.0) : 0.0;
    const double drawn = figuresMs > 0.0 ? double(sinceMs) / figuresMs : 0.0;
    double trace = outline * (drawn < 1.0 ? hand(drawn) : drawn); // pasado el final sigue contando: asoma lo de dentro
    const double elapsedMs = std::max(0.0, double(sinceMs) - figuresMs);
    double total = 0.0;
    for (const auto& s : m_doc.strokes())
        if (s.step == step)
            total += inkLength(s);
    const double inkMs = total > 0.0 ? std::clamp(total / kInkPerMs, 200.0, 1500.0) : 0.0;
    double letters = 0.0;
    for (const auto& t : m_doc.texts())
        if (t.step == step)
            letters += letterCount(t);
    const double textMs = letters > 0.0 ? std::clamp(letters * kLetterMs, 200.0, 2000.0) : 0.0;
    double written = textMs > 0.0 ? letters * std::min(1.0, elapsedMs / textMs) : 0.0;
    const double fade = CameraTravel::eased(elapsedMs / kFadeMs);
    double left = inkMs > 0.0 ? total * hand(std::min(1.0, elapsedMs / inkMs)) : 0.0;

    const auto layerOpacity = [&](const QString& layerId) {
        const QString key = itemLayerKey(layerId);
        for (const auto& layer : m_doc.currentPage().layers)
            if (layer.id == key)
                return layer.visible ? std::clamp(layer.opacity, 0.05, 1.0) : 0.0;
        return 1.0;
    };
    const bool dark = isCurrentSheetDark();
    p.save();
    p.setClipRect(targetRect, Qt::IntersectClip);
    p.translate(targetRect.topLeft());
    p.scale(targetRect.width() / worldRect.width(), targetRect.height() / worldRect.height());
    p.translate(-worldRect.topLeft());
    const auto appear = [&](const auto& item, auto draw) {
        if (item.step != step)
            return;
        p.save();
        p.setOpacity(fade * layerOpacity(item.layerId));
        draw();
        p.restore();
    };
    for (const auto& image : m_doc.images())
        if (!image.isPdfPage && !image.image.isNull())
            appear(image, [&] { drawImageItem(p, image, image.image); });
    for (const auto& shape : m_doc.shapes()) {
        if (shape.step != step)
            continue;
        const double length = shapeInkLength(shape);
        if (length <= 0.0) {
            appear(shape, [&] { drawShape(p, shape); });
            continue;
        }
        const double doneMs = (trace - length) * figuresMs / outline; // desde que se cerró su contorno
        const bool curve = shape.kind == ShapeKind::Axes && !shape.label.trimmed().isEmpty();
        p.save();
        p.setOpacity(layerOpacity(shape.layerId));
        drawShapeTraced(p, shape, trace, std::clamp(doneMs / (curve ? kCurveMs : kFadeMs), 0.0, 1.0));
        p.restore();
        trace -= length;
    }
    for (const auto& stroke : m_doc.strokes()) {
        if (stroke.step != step)
            continue;
        const double length = inkLength(stroke);
        p.save();
        p.setOpacity(layerOpacity(stroke.layerId));
        drawStroke(p, length <= left ? stroke : inkUpTo(stroke, left), !dark);
        p.restore();
        left -= length;
        if (left < 0.0)
            break;
    }
    for (const auto& text : m_doc.texts())
        appear(text, [&] {
            const double count = letterCount(text);
            if (written > 0.0)
                drawRichTextItem(p, text, dark, count > 0.0 ? std::min(1.0, written / count) : 1.0);
            written -= count;
        });
    p.restore();
    return elapsedMs >= std::max({restMs, inkMs, textMs});
}

// Resalta la forma de lo señalado, no su recuadro: el de un triángulo taparía todo lo que lleva dentro.
void CanvasWidget::renderFocusedStep(QPainter& p, const QRectF& worldRect, const QRectF& targetRect) const {
    if (m_focusStep <= 0 || worldRect.isEmpty())
        return;
    const double scale = targetRect.width() / worldRect.width(), px = 1.0 / scale;
    p.save();
    p.setClipRect(targetRect, Qt::IntersectClip);
    p.translate(targetRect.topLeft());
    p.scale(scale, scale);
    p.translate(-worldRect.topLeft());
    p.setBrush(Qt::NoBrush);
    QColor halo = kMarkBlue;
    halo.setAlphaF(0.35f);
    const auto outline = [&](const QPainterPath& path, double size) {
        p.setPen(QPen(halo, size + 12.0 * px, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
    };
    for (const auto& s : m_doc.strokes()) {
        if (s.step != m_focusStep || s.points.isEmpty())
            continue;
        QPolygonF line;
        for (const auto& point : s.points)
            line.append({point.x, point.y});
        if (line.size() == 1)
            line.append(line.first() + QPointF(0.01 * px, 0.0));
        QPainterPath path;
        path.addPolygon(line);
        outline(path, s.size);
    }
    for (const auto& s : m_doc.shapes())
        if (s.step == m_focusStep)
            outline(geometry_detail::shapePath(s), s.size);
    p.setPen(QPen(kMarkBlue, 1.3 * px));
    const auto frame = [&](const QRectF& r) { p.drawRoundedRect(r.adjusted(-6 * px, -6 * px, 6 * px, 6 * px), 8 * px, 8 * px); };
    for (const auto& t : m_doc.texts())
        if (t.step == m_focusStep)
            frame(t.bounds);
    for (const auto& i : m_doc.images())
        if (i.step == m_focusStep)
            frame(i.rect);
    p.restore();
}

// Con el panel abierto: el número de cada paso, el señalado y lo que se está encerrando.
void CanvasWidget::drawStepBadges(QPainter& p) const {
    if (!m_preparingSteps || isMovingContent())
        return;
    const auto steps = pageSteps();
    QMap<int, QPointF> spots; // solo de los pasos de una única figura
    QMap<int, int> count;
    forEachItem([&](const auto& item, const QRectF&) { ++count[item.step]; });
    for (const auto& s : m_doc.shapes())
        if (s.step > 0 && count.value(s.step) == 1)
            spots.insert(s.step, badgeSpot(s, s.bounds));
    struct BadgePos {
        int step = 0;
        int order = 0;
        QPointF pos;
    };
    QVector<BadgePos> positions;
    positions.reserve(steps.size());
    int order = 0;
    for (auto it = steps.cbegin(); it != steps.cend(); ++it) {
        ++order;
        QPointF at = spots.contains(it.key()) ? worldToScreen(spots.value(it.key()))
                                              : worldToScreen(it.value().topLeft()) - QPointF(8.0, 8.0);
        // Evitar que dos insignias se tapen si coinciden en pantalla.
        for (int tries = 0; tries < 6; ++tries) {
            bool overlaps = false;
            for (const auto& prev : std::as_const(positions)) {
                if (std::hypot(at.x() - prev.pos.x(), at.y() - prev.pos.y()) < 22.0) {
                    overlaps = true;
                    break;
                }
            }
            if (!overlaps)
                break;
            at += QPointF(24.0, (tries % 2 == 0) ? 0.0 : 12.0);
        }
        positions.append({it.key(), order, at});
    }

    p.save();
    p.resetTransform();
    p.setClipping(false);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF screen(rect());
    renderFocusedStep(p, QRectF(screenToWorld(screen.topLeft()), screenToWorld(screen.bottomRight())), screen);

    // Guía discontinua con pequeña flecha entre paso k y k+1 para clarificar el orden.
    if (positions.size() >= 2) {
        QColor guide = kMarkBlue;
        guide.setAlphaF(0.45f);
        QPen dashPen(guide, 1.6, Qt::DashLine, Qt::RoundCap);
        QPen headPen(guide, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        for (int i = 1; i < positions.size(); ++i) {
            const QPointF a = positions[i - 1].pos;
            const QPointF b = positions[i].pos;
            const double dx = b.x() - a.x();
            const double dy = b.y() - a.y();
            const double dist = std::hypot(dx, dy);
            if (dist < 30.0)
                continue;
            const QPointF dir(dx / dist, dy / dist);
            const double rA = positions[i - 1].step == m_focusStep ? 13.0 : 11.0;
            const double rB = positions[i].step == m_focusStep ? 13.0 : 11.0;
            const QPointF start = a + dir * (rA + 3.0);
            const QPointF end = b - dir * (rB + 3.0);
            p.setPen(dashPen);
            p.drawLine(start, end);
            const QPointF perp(-dir.y(), dir.x());
            p.setPen(headPen);
            p.drawLine(end, end - dir * 7.0 + perp * 4.5);
            p.drawLine(end, end - dir * 7.0 - perp * 4.5);
        }
    }

    p.setFont(editorTabularFont(11.0, QFont::DemiBold));
    for (const auto& bp : std::as_const(positions)) {
        const double radius = bp.step == m_focusStep ? 13.0 : 11.0;
        const QRectF badge = QRectF(-radius, -radius, radius * 2.0, radius * 2.0).translated(bp.pos);
        p.setPen(QPen(Qt::white, 2.0));
        p.setBrush(kMarkBlue);
        p.drawEllipse(badge);
        p.setPen(Qt::white);
        p.drawText(badge, Qt::AlignCenter, QString::number(bp.order));
    }
    if (m_mode == InteractionMode::StepPick)
        drawMarquee(p);
    p.restore();
}

// Lo que se está encerrando ahora mismo.
void CanvasWidget::drawMarquee(QPainter& p) const {
    QColor tint = kMarkBlue;
    tint.setAlphaF(0.10f);
    p.setPen(QPen(kMarkBlue, 1.2, Qt::DashLine));
    p.setBrush(tint);
    p.drawRoundedRect(QRectF(worldToScreen(m_pickFrom), worldToScreen(m_pickTo)).normalized(), 5.0, 5.0);
}

// El marco de lo que ven los alumnos, con un asa para moverlo y las esquinas para agrandarlo.
void CanvasWidget::drawAudienceZoom(QPainter& p) const {
    const bool marking = m_mode == InteractionMode::ZoomMark;
    if (m_playingHere || (!marking && gripFrame().isEmpty()))
        return;
    p.save();
    p.resetTransform();
    p.setClipping(false);
    p.setRenderHint(QPainter::Antialiasing);
    if (marking) {
        drawMarquee(p);
        p.restore();
        return;
    }
    p.setPen(QPen(kMarkBlue, 2.0));
    p.setBrush(Qt::NoBrush);
    p.drawRect(QRectF(zoomGripSpot(ZoomGrip::TopLeft), zoomGripSpot(ZoomGrip::BottomRight)));
    if (m_scene >= 0 && focusedScene() < 0) {
        p.restore();
        return;
    }
    for (const ZoomGrip corner : {ZoomGrip::TopLeft, ZoomGrip::TopRight, ZoomGrip::BottomRight, ZoomGrip::BottomLeft})
        drawSelectionHandle(p, zoomGripSpot(corner), 0.8);
    const QPointF grip = zoomGripSpot(ZoomGrip::Move);
    p.setPen(Qt::NoPen);
    p.setBrush(kMarkBlue);
    p.drawRoundedRect(QRectF(grip - QPointF(24.0, 11.0), QSizeF(48.0, 22.0)), 11.0, 11.0);
    p.setBrush(Qt::white);
    for (const double x : {-8.0, 0.0, 8.0})
        p.drawEllipse(grip + QPointF(x, 0.0), 2.0, 2.0);
    p.restore();
}

} // namespace finily
