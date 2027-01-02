#include "GeometryEngine.h"
#include "GeometryInternal.h"

#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPointF>
#include <QRectF>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>

namespace finily {
using namespace geometry_detail;
namespace {

struct ShapeSnapPoints {
    QVector<QPointF> primary;
    QVector<QPointF> midpoints;
};

ShapeSnapPoints collectShapeSnapPoints(const ShapeItem& shape) {
    ShapeSnapPoints pts;
    const auto& v = shape.vertices;
    if (v.size() < 2)
        return pts;
    switch (shape.kind) {
    case ShapeKind::Line:
        if (isDividerMark(shape)) {
            pts.primary.append((v[0] + v[1]) * 0.5);
        } else if (!isEdgeMark(shape) && !isHighlightOverlay(shape)) {
            pts.primary = {v[0], v[1]};
            pts.midpoints = {(v[0] + v[1]) * 0.5};
        }
        break;
    case ShapeKind::Circle: {
        pts.primary = v;
        const QRectF b = ovalBounds(shape);
        pts.primary += {QPointF(b.center().x(), b.top()), QPointF(b.center().x(), b.bottom()),
                        QPointF(b.left(), b.center().y()), QPointF(b.right(), b.center().y())};
        break;
    }
    case ShapeKind::Ellipse: {
        // Centro + los 4 extremos de los ejes (arriba, abajo, izquierda, derecha).
        const QRectF b = ovalBounds(shape);
        pts.primary = {b.center(), QPointF(b.center().x(), b.top()), QPointF(b.center().x(), b.bottom()),
                       QPointF(b.left(), b.center().y()), QPointF(b.right(), b.center().y())};
        break;
    }
    case ShapeKind::Rectangle: {
        const auto corners = getShapeHandles(shape);
        pts.primary = corners;
        pts.primary.append(QRectF(v[0], v[1]).center());
        if (corners.size() == 4) {
            for (int i = 0; i < 4; ++i)
                pts.midpoints.append((corners[i] + corners[(i + 1) % 4]) * 0.5);
        }
        break;
    }
    case ShapeKind::Solid3D:
        pts.primary = buildSolid3D(shape).vertices;
        break;
    case ShapeKind::Triangle:
        pts.primary = v;
        if (v.size() >= 3) {
            pts.primary.append((v[0] + v[1] + v[2]) / 3.0);
            pts.midpoints = {(v[0] + v[1]) * 0.5, (v[1] + v[2]) * 0.5, (v[2] + v[0]) * 0.5};
        }
        break;
    case ShapeKind::Polyline:
        pts.primary = v;
        for (qsizetype i = 1; i < v.size(); ++i)
            pts.midpoints.append((v[i - 1] + v[i]) * 0.5);
        if (shape.closed && v.size() >= 3)
            pts.midpoints.append((v.back() + v.front()) * 0.5);
        break;
    case ShapeKind::Curve:
    case ShapeKind::Arc:
    case ShapeKind::Sector:
    case ShapeKind::AngleMarker:
    case ShapeKind::Brace:
        pts.primary = v;
        break;
    default:
        break;
    }
    return pts;
}

struct StraightEdge {
    QPointF a;
    QPointF b;
    double len = 0.0;
    double minX = 0.0;
    double maxX = 0.0;
    double minY = 0.0;
    double maxY = 0.0;
};

QVector<StraightEdge> collectStraightEdges(const QVector<ShapeItem>& shapes, const QString& excluded) {
    QVector<StraightEdge> edges;
    auto addEdge = [&](const QPointF& a, const QPointF& b) {
        const double len = length(b - a);
        if (len < 1e-4)
            return;
        edges.append({
            a, b, len,
            std::min(a.x(), b.x()), std::max(a.x(), b.x()),
            std::min(a.y(), b.y()), std::max(a.y(), b.y())
        });
    };

    for (const auto& s : shapes) {
        if ((!excluded.isEmpty() && s.id == excluded)
            || (s.kind != ShapeKind::Line && s.kind != ShapeKind::Triangle
                && s.kind != ShapeKind::Rectangle && s.kind != ShapeKind::Polyline
                && s.kind != ShapeKind::Solid3D)
            || isEdgeMark(s) || isHighlightOverlay(s) || isPhysicsSpring(s)
            || s.vertices.size() < 2)
            continue;
        const auto& v = s.vertices;
        if (s.kind == ShapeKind::Line) {
            addEdge(v[0], v[1]);
        } else if (s.kind == ShapeKind::Triangle) {
            if (v.size() >= 3) {
                addEdge(v[0], v[1]);
                addEdge(v[1], v[2]);
                addEdge(v[2], v[0]);
            } else {
                addEdge(v[0], v[1]);
            }
        } else if (s.kind == ShapeKind::Rectangle) {
            const QRectF r = QRectF(v[0], v[1]).normalized();
            addEdge(r.topLeft(), r.topRight());
            addEdge(r.topRight(), r.bottomRight());
            addEdge(r.bottomRight(), r.bottomLeft());
            addEdge(r.bottomLeft(), r.topLeft());
        } else if (s.kind == ShapeKind::Polyline) {
            for (qsizetype i = 1; i < v.size(); ++i)
                addEdge(v[i - 1], v[i]);
            if (s.closed && v.size() >= 3)
                addEdge(v.back(), v.front());
        } else if (s.kind == ShapeKind::Solid3D) {
            const auto g = buildSolid3D(s);
            auto extractPath = [&](const QPainterPath& path) {
                QPointF cur;
                bool hasCur = false;
                for (int i = 0; i < path.elementCount(); ++i) {
                    const auto el = path.elementAt(i);
                    if (el.isMoveTo()) {
                        cur = QPointF(el.x, el.y);
                        hasCur = true;
                    } else if (el.isLineTo()) {
                        const QPointF nxt(el.x, el.y);
                        if (hasCur)
                            addEdge(cur, nxt);
                        cur = nxt;
                        hasCur = true;
                    } else {
                        hasCur = false;
                    }
                }
            };
            extractPath(g.vis);
            extractPath(g.hid);
        }
    }
    return edges;
}

} // namespace

std::optional<ShapeRest> restOnShapes(const ShapeItem& shape, const QVector<ShapeItem>& shapes, double zoom, int strength) {
    if (isEdgeMark(shape) || isHighlightOverlay(shape) || isPhysicsSpring(shape) || shape.kind == ShapeKind::Line
        || (shape.kind == ShapeKind::Polyline && !shape.closed))
        return std::nullopt;
    static constexpr double kReach[] = {14.0, 26.0, 48.0}; // píxeles de pantalla
    const double reach = kReach[std::clamp(strength, 0, 2)] / std::max(0.01, zoom);
    const QPointF center = shapeGeometryBounds(shape).center();
    const auto own = collectStraightEdges({shape}, {});
    QVector<QPointF> outline;
    for (const auto& e : own)
        outline << e.a << e.b;
    if (outline.isEmpty()) { // redondas: se apoyan sin girar
        const QRectF box = shapeGeometryBounds(shape);
        for (int i = 0; i < 72; ++i) {
            const double t = i * std::numbers::pi / 36.0;
            outline.append(center + QPointF(std::cos(t) * box.width(), std::sin(t) * box.height()) * 0.5);
        }
    }
    std::optional<ShapeRest> best;
    double bestGap = reach;
    for (const auto& edge : collectStraightEdges(shapes, shape.id)) {
        const QPointF u = (edge.b - edge.a) / edge.len;
        QPointF n(-u.y(), u.x());
        if (QPointF::dotProduct(center - edge.a, n) < 0.0)
            n = -n; // del lado donde está la figura
        const double along = QPointF::dotProduct(center - edge.a, u);
        if (along < 0.0 || along > edge.len)
            continue;
        // El lado propio que mira hacia ese apoyo y menos obliga a girar.
        double turn = 0.0;
        // Al apoyarse solo giran las figuras cerradas y los arcos: una línea suelta no se tuerce sola.
        const bool openLine = shape.kind == ShapeKind::Line || shape.kind == ShapeKind::Curve
            || shape.kind == ShapeKind::Brace || (shape.kind == ShapeKind::Polyline && !shape.closed);
        if (!own.isEmpty() && !openLine && canTurnShape(shape)) {
            double least = std::numbers::pi;
            for (const auto& side : own) {
                QPointF out((side.b - side.a).y(), -(side.b - side.a).x());
                if (QPointF::dotProduct((side.a + side.b) * 0.5 - center, out) < 0.0)
                    out = -out;
                const double t = std::remainder(std::atan2(-n.y(), -n.x()) - std::atan2(out.y(), out.x()), 2.0 * std::numbers::pi);
                if (std::abs(t) < std::abs(least))
                    least = t;
            }
            if (std::abs(least) < std::numbers::pi)
                turn = least;
        }
        const double c = std::cos(turn), s = std::sin(turn);
        double gap = std::numeric_limits<double>::max(), from = gap, to = -gap;
        double touching = gap; // lo que falta para tocar tal como viene, sin girar
        QVector<QPointF> turned;
        for (const QPointF& p : std::as_const(outline)) {
            const QPointF d = p - center;
            turned.append(center + QPointF(d.x() * c - d.y() * s, d.x() * s + d.y() * c));
            gap = std::min(gap, QPointF::dotProduct(turned.last() - edge.a, n));
            touching = std::min(touching, QPointF::dotProduct(p - edge.a, n));
        }
        const double near = std::min(std::abs(gap), std::abs(touching));
        if (near >= bestGap)
            continue;
        ShapeRest rest{turn, -n * gap, edge.a, edge.b};
        if (!own.isEmpty()) { // una esquina cerca de la punta encaja justo en ella
            for (const QPointF& p : std::as_const(turned)) {
                if (QPointF::dotProduct(p - edge.a, n) - gap > 0.5 / zoom)
                    continue;
                from = std::min(from, QPointF::dotProduct(p - edge.a, u));
                to = std::max(to, QPointF::dotProduct(p - edge.a, u));
            }
            const double corner = reach * 0.4;
            if (std::abs(from) < corner)
                rest.delta -= u * from;
            else if (std::abs(to - edge.len) < corner)
                rest.delta += u * (edge.len - to);
        }
        bestGap = near;
        best = rest;
    }
    return best;
}

namespace {

// Los vértices unidos por un lado al que se arrastra, y el siguiente de cada uno (para el ángulo recto).
struct VertexSide { int near = -1; int beyond = -1; };

QVector<VertexSide> sidesOfVertex(const ShapeItem& shape, int index) {
    const int n = int(shape.vertices.size());
    const bool closed = shape.kind == ShapeKind::Triangle || shape.closed;
    if ((shape.kind != ShapeKind::Triangle && shape.kind != ShapeKind::Polyline) || n < 3 || index < 0 || index >= n)
        return {};
    QVector<VertexSide> sides;
    for (const int step : {-1, 1}) {
        const auto at = [&](int i) { return closed ? (i + n) % n : (i >= 0 && i < n ? i : -1); };
        const int near = at(index + step);
        if (near < 0)
            continue;
        const int beyond = at(near + step);
        sides.append({near, beyond == index ? -1 : beyond});
    }
    return sides;
}

} // namespace

SnapResult snapDraggedVertex(const ShapeItem& shape, int index, const QPointF& raw,
                             const std::optional<QPointF>& anchor, const QVector<ShapeItem>& allShapes,
                             double zoom, const SmartGuideOptions& opts, bool fineAngle) {
    zoom = std::max(0.01, zoom);
    if (!opts.enabled)
        return {raw, {}};

    // Sus propias marcas de ángulo se mueven con ella: si atrajeran, el vértice se quedaría pegado donde estaba.
    const auto ownMark = [&](const ShapeItem& s) {
        return isAutoVertexAngle(s) && std::any_of(s.attachments.cbegin(), s.attachments.cend(),
                                                   [&](const ShapeAttachment& a) { return a.targetId == shape.id; });
    };
    QVector<ShapeItem> shapes = allShapes;
    if (std::any_of(allShapes.cbegin(), allShapes.cend(), ownMark))
        shapes.removeIf(ownMark);

    // Solo sirven de apoyo los vértices que la regla de la figura deja quietos.
    ShapeItem trial = shape;
    applyHandleDrag(trial, index, raw);
    const auto& v = shape.vertices;
    const auto stays = [&](int i) { return i >= 0 && length(trial.vertices[i] - v[i]) < 1e-6; };
    QVector<VertexSide> sides = sidesOfVertex(shape, index);
    if (!sides.isEmpty() && (trial.vertices.size() != v.size() || length(trial.vertices[index] - raw) > 1e-6))
        sides.clear();
    sides.removeIf([&](const VertexSide& side) { return !stays(side.near); });

    SnapResult external = snapPointWithGuides(raw, sides.isEmpty() ? anchor : std::optional(v[sides.first().near]),
                                              shapes, shape.id, zoom, opts, fineAngle);
    if (external.contact)
        return external;
    const auto directed = [](const SnapResult& r) {
        return std::any_of(r.guides.cbegin(), r.guides.cend(), [](const SmartGuide& g) { return g.isAngleGuide; });
    };
    if (sides.size() > 1) {
        const SnapResult other = snapPointWithGuides(raw, v[sides[1].near], shapes, shape.id, zoom, opts, fineAngle);
        if (directed(other) && (!directed(external) || length(other.point - raw) < length(external.point - raw)))
            external = other;
    }
    if (sides.isEmpty())
        return snapShapeVertex(shape, index, external, raw, zoom, opts);
    if (fineAngle)
        return external;

    // Rectas donde un lado propio queda horizontal, vertical o a 90° del lado vecino.
    struct Rail { QPointF from, dir; double reach, error; QVector<SmartGuide> guides; };
    QVector<Rail> rails;
    const auto addRail = [&](const QPointF& from, const QPointF& dir, double reach, const QVector<SmartGuide>& guides) {
        const double error = std::abs(dot(raw - from, QPointF(-dir.y(), dir.x())));
        if (error <= reach)
            rails.append({from, dir, reach, error, guides});
    };
    for (const VertexSide& side : std::as_const(sides)) {
        const QPointF from = v[side.near];
        const double len = length(raw - from);
        if (len < 10.0 / zoom)
            continue;
        const double reach = std::max(6.0 / zoom, len * std::sin(3.0 * std::numbers::pi / 180.0));
        if (opts.orthoPerpGuides) {
            addRail(from, {1, 0}, reach, {{from, from, QStringLiteral("0°"), true, SmartGuideKind::Angle}});
            addRail(from, {0, 1}, reach, {{from, from, QStringLiteral("90°"), true, SmartGuideKind::Angle}});
        }
        if (opts.parallelGuides && stays(side.beyond) && length(v[side.beyond] - from) > 10.0 / zoom) {
            const QPointF u = (v[side.beyond] - from) / length(v[side.beyond] - from);
            addRail(from, {-u.y(), u.x()}, reach,
                    {{from, from, QStringLiteral("⊥ 90°"), true, SmartGuideKind::Angle},
                     {from, v[side.beyond], {}, false, SmartGuideKind::ReferenceEdge}});
        }
    }
    if (opts.alignXY) { // y a la altura de cualquier otro vértice de la figura
        for (int i = 0; i < v.size(); ++i) {
            if (i == index || !stays(i))
                continue;
            addRail(v[i], {1, 0}, 7.0 / zoom, {{v[i], v[i], {}, false, SmartGuideKind::Align}});
            addRail(v[i], {0, 1}, 7.0 / zoom, {{v[i], v[i], {}, false, SmartGuideKind::Align}});
        }
    }
    if (rails.isEmpty())
        return directed(external) ? external : snapShapeVertex(shape, index, external, raw, zoom, opts);

    SnapResult result;
    const auto follow = [&](const Rail& rail) {
        for (SmartGuide guide : rail.guides) {
            if (guide.kind != SmartGuideKind::ReferenceEdge)
                guide.b = result.point;
            result.guides.append(guide);
        }
    };
    // Si dos se cruzan al alcance, las dos a la vez: un lado horizontal y el otro vertical.
    const Rail* first = nullptr;
    const Rail* second = nullptr;
    double nearest = std::numeric_limits<double>::infinity();
    for (qsizetype i = 0; i < rails.size(); ++i) {
        for (qsizetype j = i + 1; j < rails.size(); ++j) {
            const Rail& a = rails[i];
            const Rail& b = rails[j];
            const double cross = a.dir.x() * b.dir.y() - a.dir.y() * b.dir.x();
            if (std::abs(cross) < 0.05)
                continue;
            const QPointF gap = b.from - a.from;
            const QPointF at = a.from + a.dir * ((gap.x() * b.dir.y() - gap.y() * b.dir.x()) / cross);
            const double d = length(at - raw);
            // Nunca encima de otro vértice: ahí la figura se aplasta.
            if (d >= nearest || d > std::hypot(a.reach, b.reach)
                || std::any_of(sides.cbegin(), sides.cend(), [&](const VertexSide& s) { return length(at - v[s.near]) < 10.0 / zoom; }))
                continue;
            nearest = d;
            result.point = at;
            first = &a;
            second = &b;
        }
    }
    if (first) {
        follow(*first);
        follow(*second);
        return result;
    }
    const Rail& rail = *std::min_element(rails.cbegin(), rails.cend(),
                                         [](const Rail& a, const Rail& b) { return a.error < b.error; });
    result.point = rail.from + rail.dir * dot(raw - rail.from, rail.dir);
    // Sobre ese lado ya recto, también puede alinearse con otra figura.
    const bool flat = rail.dir.y() == 0.0, upright = rail.dir.x() == 0.0;
    std::optional<SmartGuide> aligned;
    if (opts.alignXY && (flat || upright)) {
        const auto free = snapPointWithGuides(raw, std::nullopt, shapes, shape.id, zoom, opts);
        for (const SmartGuide& guide : free.guides) {
            if (guide.kind != SmartGuideKind::Align)
                continue;
            if (flat && guide.a.x() == guide.b.x())
                result.point.setX(guide.a.x());
            else if (upright && guide.a.y() == guide.b.y())
                result.point.setY(guide.a.y());
            else
                continue;
            aligned = guide;
            aligned->b = result.point;
        }
    }
    follow(rail);
    if (aligned)
        result.guides.append(*aligned);
    return result;
}

SnapResult snapShapeVertex(const ShapeItem& shape, int index, const SnapResult& external,
                           QPointF raw, double zoom, const SmartGuideOptions& guideOpts) {
    if (!guideOpts.enabled || !guideOpts.alignXY || external.contact)
        return external;
    zoom = std::max(.01, zoom);
    const auto handles = getShapeHandles(shape);
    if (index < 0 || index >= handles.size())
        return external;
    const auto original = handles[index];
    auto findAxis = [&](auto coordinate) -> std::optional<QPointF> {
        double best = 7 / zoom;
        std::optional<QPointF> match;
        for (int i = 0; i < handles.size(); ++i) {
            const double error = std::abs(coordinate(raw) - coordinate(handles[i]));
            if (i != index && error < best) {
                best = error;
                match = handles[i];
            }
        }
        if (!match && std::abs(coordinate(raw) - coordinate(original)) < best)
            match = original;
        return match;
    };
    const auto x = findAxis([](QPointF p) { return p.x(); });
    const auto y = findAxis([](QPointF p) { return p.y(); });
    if (!x && !y)
        return external;
    SnapResult result = external;
    if (x) result.point.setX(x->x());
    if (y) result.point.setY(y->y());
    if (x) result.guides.append({*x, result.point, {}, false, SmartGuideKind::Align});
    if (y) result.guides.append({*y, result.point, {}, false, SmartGuideKind::Align});
    return result;
}

void drawSmartGuides(QPainter& painter, const QVector<SmartGuide>& guides, double zoom) {
    zoom = std::max(0.01, zoom);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(Qt::NoBrush);
    const QPen thin(kMarkBlue, 1.0 / zoom, Qt::SolidLine, Qt::RoundCap);
    const auto dot = [&](const QPointF& at) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawEllipse(at, 5.0 / zoom, 5.0 / zoom);
        painter.setBrush(kMarkBlue);
        painter.drawEllipse(at, 3.5 / zoom, 3.5 / zoom);
        painter.setBrush(Qt::NoBrush);
    };

    for (const auto& guide : guides) {
        const double len = length(guide.a - guide.b);
        if (guide.kind == SmartGuideKind::PointSnap || guide.kind == SmartGuideKind::Intersection) {
            dot(guide.a);
            continue;
        }
        if (len <= 1e-4)
            continue;
        switch (guide.kind) {
        case SmartGuideKind::ReferenceEdge: { // la arista que sirve de referencia, resaltada
            QColor halo = kMarkBlue;
            halo.setAlpha(70);
            painter.setPen(QPen(halo, 4.0 / zoom, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(guide.a, guide.b);
            break;
        }
        case SmartGuideKind::Align:
        case SmartGuideKind::Spacing: {
            painter.setPen(thin);
            painter.drawLine(guide.a, guide.b);
            const QPointF u = (guide.b - guide.a) / len;
            const QPointF cap = QPointF(-u.y(), u.x()) * (4.0 / zoom);
            painter.drawLine(guide.a - cap, guide.a + cap);
            painter.drawLine(guide.b - cap, guide.b + cap);
            break;
        }
        case SmartGuideKind::PageCenter:
        case SmartGuideKind::Extension:
        case SmartGuideKind::EqualSize:
            painter.setPen(thin);
            painter.drawLine(guide.a, guide.b);
            break;
        default: // Paralela y ángulo van sobre la propia línea del usuario: basta su etiqueta
            break;
        }
    }

    // Las etiquetas, siempre encima de las líneas.
    QFont font = painter.font();
    font.setPixelSize(11);
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    const QFontMetricsF metrics(font);
    for (const auto& guide : guides) {
        if (guide.label.isEmpty() || length(guide.a - guide.b) <= 1e-4)
            continue;
        const bool onLine = guide.kind == SmartGuideKind::Parallel || guide.kind == SmartGuideKind::Angle;
        if (!onLine && guide.kind != SmartGuideKind::PageCenter && guide.kind != SmartGuideKind::Spacing
            && guide.kind != SmartGuideKind::EqualSize)
            continue;
        const double h = 18.0;
        const double w = std::max(h, metrics.horizontalAdvance(guide.label) + 12.0);
        const QRectF pill(-w * 0.5, onLine ? -h - 8.0 : -h * 0.5, w, h);
        painter.save();
        painter.translate(0.5 * (guide.a + guide.b));
        painter.scale(1.0 / zoom, 1.0 / zoom);
        painter.setPen(Qt::NoPen);
        painter.setBrush(kMarkBlue);
        painter.drawRoundedRect(pill, h * 0.5, h * 0.5);
        painter.setPen(Qt::white);
        painter.drawText(pill, Qt::AlignCenter, guide.label);
        painter.restore();
    }
    painter.restore();
}

SnapResult snapPointWithGuides(const QPointF& raw, const std::optional<QPointF>& anchor,
                               const QVector<ShapeItem>& shapes, const QString& excluded,
                               double zoom, bool align, const SmartGuideOptions& guideOpts,
                               bool fineAngleStep) {
    zoom = std::max(0.01, zoom);
    SnapResult result{raw, {}};
    if (!guideOpts.enabled)
        return result;

    QVector<QPointF> primaryTargets;
    QVector<QPointF> midpointTargets;
    if (guideOpts.snapKeyPoints || (align && guideOpts.alignXY)) {
        for (const auto& shape : shapes) {
            if ((excluded.isEmpty() || shape.id != excluded) && shape.vertices.size() >= 2) {
                const auto pts = collectShapeSnapPoints(shape);
                primaryTargets += pts.primary;
                midpointTargets += pts.midpoints;
            }
        }
    }

    const QVector<StraightEdge> straightEdges = (guideOpts.snapKeyPoints || (align && guideOpts.parallelGuides))
        ? collectStraightEdges(shapes, excluded)
        : QVector<StraightEdge>{};

    if (guideOpts.snapKeyPoints) {
        auto joined = [](QPointF point, SmartGuideKind kind) {
            SnapResult snap{point, {}, true};
            snap.guides.append({point, point, QString(), false, kind});
            return snap;
        };

        // 1. Vértice / centro (12 / zoom)
        double nearestVertex = 12.0 / zoom;
        std::optional<QPointF> vertex;
        for (const QPointF& target : primaryTargets) {
            const double d = length(raw - target);
            if (d < nearestVertex) {
                nearestVertex = d;
                vertex = target;
            }
        }
        if (vertex)
            return joined(*vertex, SmartGuideKind::PointSnap);

        // 2. Intersección estricta entre pares de aristas rectas cercanas (10 / zoom)
        const double boxPad = 14.0 / zoom;
        const double searchMinX = raw.x() - boxPad;
        const double searchMaxX = raw.x() + boxPad;
        const double searchMinY = raw.y() - boxPad;
        const double searchMaxY = raw.y() + boxPad;
        QVector<const StraightEdge*> nearbyEdges;
        for (const auto& edge : straightEdges) {
            if (edge.maxX >= searchMinX && edge.minX <= searchMaxX
                && edge.maxY >= searchMinY && edge.minY <= searchMaxY) {
                nearbyEdges.append(&edge);
            }
        }
        double nearestIntersection = 10.0 / zoom;
        std::optional<QPointF> intersectionPt;
        for (qsizetype i = 0; i < nearbyEdges.size(); ++i) {
            const StraightEdge& e1 = *nearbyEdges[i];
            const QPointF d1 = e1.b - e1.a;
            for (qsizetype j = i + 1; j < nearbyEdges.size(); ++j) {
                const StraightEdge& e2 = *nearbyEdges[j];
                if (e1.maxX < e2.minX || e2.maxX < e1.minX || e1.maxY < e2.minY || e2.maxY < e1.minY)
                    continue;
                const QPointF d2 = e2.b - e2.a;
                const double denom = d1.x() * d2.y() - d1.y() * d2.x();
                if (std::abs(denom) < 1e-9)
                    continue;
                const QPointF diff = e2.a - e1.a;
                const double t = (diff.x() * d2.y() - diff.y() * d2.x()) / denom;
                const double u = (diff.x() * d1.y() - diff.y() * d1.x()) / denom;
                if (t < -1e-6 || t > 1.0 + 1e-6 || u < -1e-6 || u > 1.0 + 1e-6)
                    continue;
                const QPointF pt = e1.a + d1 * std::clamp(t, 0.0, 1.0);
                // Excluir extremos compartidos / contactos terminales
                if (std::min(length(pt - e1.a), length(pt - e1.b)) <= 1e-3
                    || std::min(length(pt - e2.a), length(pt - e2.b)) <= 1e-3)
                    continue;
                const double d = length(raw - pt);
                if (d < nearestIntersection) {
                    nearestIntersection = d;
                    intersectionPt = pt;
                }
            }
        }
        if (intersectionPt)
            return joined(*intersectionPt, SmartGuideKind::Intersection);

        // 3. Punto medio de arista (9 / zoom)
        double nearestMid = 9.0 / zoom;
        std::optional<QPointF> midpoint;
        for (const QPointF& target : midpointTargets) {
            const double d = length(raw - target);
            if (d < nearestMid) {
                nearestMid = d;
                midpoint = target;
            }
        }
        if (midpoint)
            return joined(*midpoint, SmartGuideKind::PointSnap);

        // 4. Contorno anclado (9 / zoom) y 5. Contorno libre (7 / zoom)
        double bestBoundaryDist = 7.0 / zoom;
        double anchoredDistance = 9.0 / zoom;
        const QRectF contactArea(raw - QPointF(anchoredDistance, anchoredDistance),
                                 QSizeF(anchoredDistance * 2.0, anchoredDistance * 2.0));
        std::optional<QPointF> boundarySnap;
        std::optional<QPointF> anchoredBoundary;
        for (const auto& shape : shapes) {
            if ((!excluded.isEmpty() && shape.id == excluded)
                || shape.kind == ShapeKind::ShadedRegion || shape.vertices.size() < 2
                || isEdgeMark(shape) || isHighlightOverlay(shape))
                continue;
            const QRectF shapeBox = shape.bounds.isValid() ? shape.bounds : computeShapeBounds(shape);
            if (!shapeBox.adjusted(-1.0, -1.0, 1.0, 1.0).intersects(contactArea))
                continue;
            const auto boundary = closestOutlinePoint(shape, raw);
            if (!boundary)
                continue;
            const double d = length(raw - *boundary);
            if (d < bestBoundaryDist) {
                bestBoundaryDist = d;
                boundarySnap = boundary;
            }
            const bool centeredShape = shape.kind == ShapeKind::Circle || shape.kind == ShapeKind::Ellipse
                || shape.kind == ShapeKind::Rectangle;
            if (anchor && centeredShape && length(*anchor - ovalBounds(shape).center()) < 1e-6
                && d < std::min(anchoredDistance, length(*boundary - *anchor) * 0.55)) {
                anchoredDistance = d;
                anchoredBoundary = boundary;
            }
        }
        if (anchoredBoundary)
            return joined(*anchoredBoundary, SmartGuideKind::PointSnap);
        if (boundarySnap)
            return joined(*boundarySnap, SmartGuideKind::PointSnap);
    }

    if (!align)
        return result;

    // 3. Guías direccionales: Paralelas (∥ / ∥ =), Perpendiculares (⊥ 90°) y Cardinales (0°/90°). Las diagonales, con Mayús.
    bool angleSnapped = false;
    bool equalLenSnapped = false;
    if ((guideOpts.orthoPerpGuides || guideOpts.parallelGuides || fineAngleStep) && anchor && length(raw - *anchor) > 10.0 / zoom) {
        const QPointF delta = raw - *anchor;
        const double deltaLen = length(delta);
        const QPointF dirUnit = delta / deltaLen;
        const double headingDeg = std::atan2(delta.y(), delta.x()) * 180.0 / std::numbers::pi;

        if (fineAngleStep) {
            const double snappedAngle = std::round(headingDeg / 15.0) * 15.0;
            const double diff = std::abs(std::remainder(headingDeg - snappedAngle, 360.0));
            if (diff <= 7.5) {
                const double rad = snappedAngle * std::numbers::pi / 180.0;
                result.point = *anchor + QPointF(std::cos(rad), std::sin(rad)) * deltaLen;
                int mod180 = qRound(std::fmod(snappedAngle + 360.0, 180.0)) % 180;
                if (mod180 < 0)
                    mod180 += 180;
                result.guides.append({*anchor, result.point, QString::number(mod180) + QStringLiteral("°"),
                                      true, SmartGuideKind::Angle});
                angleSnapped = true;
            }
        } else {
            enum class DirSnapKind { None, Cardinal, Parallel, Perpendicular };
            struct DirCandidate {
                DirSnapKind kind = DirSnapKind::None;
                double angleErrDeg = std::numeric_limits<double>::infinity();
                int priorityTier = 0;
                double edgeDist = std::numeric_limits<double>::infinity();
                bool equalLen = false;
                QPointF targetPoint;
                QString label;
                QPointF refA;
                QPointF refB;
                QPointF perpFoot;
            };

            auto isBetter = [](const DirCandidate& a, const DirCandidate& b) -> bool {
                if (b.kind == DirSnapKind::None)
                    return true;
                if (a.angleErrDeg + 1e-4 < b.angleErrDeg)
                    return true;
                if (b.angleErrDeg + 1e-4 < a.angleErrDeg)
                    return false;
                if (a.priorityTier != b.priorityTier)
                    return a.priorityTier > b.priorityTier;
                return a.edgeDist < b.edgeDist;
            };

            DirCandidate best;

            // A) Cardinales (0°, 90°, 180°, 270°, ±3.0°)
            for (double angle : {0.0, 90.0, 180.0, 270.0}) {
                if (!guideOpts.orthoPerpGuides)
                    break;
                const double diff = std::abs(std::remainder(headingDeg - angle, 360.0));
                if (diff <= 3.0) {
                    const double rad = angle * std::numbers::pi / 180.0;
                    const QString lbl = (int(angle) % 180 == 0) ? QStringLiteral("0°") : QStringLiteral("90°");
                    DirCandidate c{DirSnapKind::Cardinal, diff, 2, 0.0, false,
                                   *anchor + QPointF(std::cos(rad), std::sin(rad)) * deltaLen,
                                   lbl, {}, {}, {}};
                    if (isBetter(c, best))
                        best = c;
                }
            }

            // B) Paralelas (∥ / ∥ =) y C) Perpendiculares (⊥ 90°) a aristas rectas existentes
            for (const auto& edge : straightEdges) {
                if (!guideOpts.parallelGuides || edge.len < 10.0)
                    continue;
                const QPointF u = (edge.b - edge.a) / edge.len;
                const QPointF n(-u.y(), u.x());
                const bool axisAligned = (std::abs(u.y()) < 1e-3 || std::abs(u.x()) < 1e-3);
                const double minSegDist = std::min(segmentDistance(*anchor, edge.a, edge.b),
                                                   segmentDistance(raw, edge.a, edge.b));

                // Paralela (∥)
                if (minSegDist < 900.0 / zoom) {
                    const double absCos = std::clamp(std::abs(dot(dirUnit, u)), 0.0, 1.0);
                    const double errDeg = std::acos(absCos) * 180.0 / std::numbers::pi;
                    if (errDeg <= 3.5) {
                        const double proj = dot(delta, u);
                        const bool eqLen = std::abs(std::abs(proj) - edge.len) <= 7.0 / zoom;
                        const double sign = (proj >= 0.0) ? 1.0 : -1.0;
                        const QPointF target = *anchor + u * (eqLen ? sign * edge.len : proj);
                        const int tier = eqLen ? 4 : (axisAligned ? 1 : 3);
                        DirCandidate c{DirSnapKind::Parallel, errDeg, tier, minSegDist, eqLen,
                                       target, eqLen ? QStringLiteral("∥ =") : QStringLiteral("∥"),
                                       edge.a, edge.b, {}};
                        if (isBetter(c, best))
                            best = c;
                    }
                }

                // Perpendicular (⊥ 90°)
                const double absSin = std::clamp(std::abs(dot(dirUnit, n)), 0.0, 1.0);
                const double perpErrDeg = std::acos(absSin) * 180.0 / std::numbers::pi;
                if (perpErrDeg <= 3.5) {
                    const double projAnchor = dot(*anchor - edge.a, u) / edge.len;
                    const double projRaw = dot(raw - edge.a, u) / edge.len;
                    const bool nearSeg = (projAnchor >= -0.15 && projAnchor <= 1.15)
                        || (projRaw >= -0.15 && projRaw <= 1.15)
                        || minSegDist < 450.0 / zoom;
                    if (nearSeg) {
                        const double signedProj = dot(delta, n);
                        const QPointF target = *anchor + n * signedProj;
                        const QPointF foot = edge.a + u * std::clamp(dot(*anchor - edge.a, u), 0.0, edge.len);
                        const int tier = axisAligned ? 1 : 3;
                        DirCandidate c{DirSnapKind::Perpendicular, perpErrDeg, tier, minSegDist, false,
                                       target, QStringLiteral("⊥ 90°"), edge.a, edge.b, foot};
                        if (isBetter(c, best))
                            best = c;
                    }
                }
            }

            if (best.kind != DirSnapKind::None) {
                angleSnapped = true;
                equalLenSnapped = best.equalLen;
                result.point = best.targetPoint;
                if (best.kind == DirSnapKind::Parallel) {
                    result.guides.append({*anchor, result.point, best.label, true, SmartGuideKind::Parallel});
                    result.guides.append({best.refA, best.refB, {}, false, SmartGuideKind::ReferenceEdge});
                } else if (best.kind == DirSnapKind::Perpendicular) {
                    result.guides.append({*anchor, result.point, best.label, true, SmartGuideKind::Angle});
                    result.guides.append({*anchor, best.perpFoot, {}, false, SmartGuideKind::Extension});
                    result.guides.append({best.refA, best.refB, {}, false, SmartGuideKind::ReferenceEdge});
                } else {
                    result.guides.append({*anchor, result.point, best.label, true, SmartGuideKind::Angle});
                }
            }
        }
    }

    // 4. Prolongación colineal de aristas existentes (SmartGuideKind::Extension)
    bool extensionSnapped = false;
    std::optional<QPointF> extensionOrigin;
    if (!angleSnapped && guideOpts.parallelGuides) {
        double bestPerpDist = 6.0 / zoom;
        double bestEndDist = std::numeric_limits<double>::infinity();
        std::optional<QPointF> bestProj;
        QPointF bestEndpoint;
        for (const auto& edge : straightEdges) {
            if (edge.len < 12.0)
                continue;
            const QPointF u = (edge.b - edge.a) / edge.len;
            const double projAlong = dot(raw - edge.a, u);
            if (projAlong >= 0.0 && projAlong <= edge.len)
                continue;
            const QPointF nearEnd = (projAlong < 0.0) ? edge.a : edge.b;
            const double endDist = length(raw - nearEnd);
            if (endDist >= 600.0 / zoom)
                continue;
            const QPointF n(-u.y(), u.x());
            const double perpDist = std::abs(dot(raw - edge.a, n));
            if (perpDist < bestPerpDist
                || (std::abs(perpDist - bestPerpDist) <= 1e-4 && endDist < bestEndDist)) {
                bestPerpDist = perpDist;
                bestEndDist = endDist;
                bestProj = edge.a + u * projAlong;
                bestEndpoint = nearEnd;
            }
        }
        if (bestProj) {
            extensionSnapped = true;
            extensionOrigin = bestEndpoint;
            result.point = *bestProj;
            result.guides.append({bestEndpoint, result.point, {}, false, SmartGuideKind::Extension});
        }
    }

    // 5. Composición inteligente: Rayo direccional (o prolongación) + Alineación X/Y de extremos
    if ((angleSnapped || extensionSnapped) && !equalLenSnapped && guideOpts.alignXY) {
        const std::optional<QPointF> rayOrigin = angleSnapped ? anchor : extensionOrigin;
        if (rayOrigin) {
            const QPointF rayVec = result.point - *rayOrigin;
            const double rayLen = length(rayVec);
            if (rayLen > 1e-6) {
                const QPointF rayDir = rayVec / rayLen;
                double bestDist = 6.0 / zoom;
                std::optional<QPointF> bestCand;
                std::optional<QPointF> bestTarget;

                auto checkTargetsForRay = [&](const QVector<QPointF>& tVec) {
                    for (const QPointF& target : tVec) {
                        if (std::abs(rayDir.x()) > 0.2) {
                            const double t = (target.x() - rayOrigin->x()) / rayDir.x();
                            if (t > 1e-3) {
                                QPointF cand = *rayOrigin + rayDir * t;
                                cand.setX(target.x());
                                const double d = length(cand - result.point);
                                if (d < bestDist) {
                                    bestDist = d;
                                    bestCand = cand;
                                    bestTarget = target;
                                }
                            }
                        }
                        if (std::abs(rayDir.y()) > 0.2) {
                            const double t = (target.y() - rayOrigin->y()) / rayDir.y();
                            if (t > 1e-3) {
                                QPointF cand = *rayOrigin + rayDir * t;
                                cand.setY(target.y());
                                const double d = length(cand - result.point);
                                if (d < bestDist) {
                                    bestDist = d;
                                    bestCand = cand;
                                    bestTarget = target;
                                }
                            }
                        }
                    }
                };

                checkTargetsForRay(primaryTargets);
                checkTargetsForRay(midpointTargets);

                if (bestCand && bestTarget) {
                    result.point = *bestCand;
                    if (!result.guides.isEmpty()
                        && (result.guides[0].isAngleGuide || result.guides[0].kind == SmartGuideKind::Extension)) {
                        result.guides[0].b = result.point;
                    }
                    result.guides.append({*bestTarget, result.point, {}, false, SmartGuideKind::Align});
                }
            }
        }
    }

    // 6. Alineación X/Y estándar cuando no hay bloqueo angular ni prolongación
    if (!angleSnapped && !extensionSnapped && guideOpts.alignXY) {
        double bestX = 5.0 / zoom, bestY = 5.0 / zoom;
        std::optional<QPointF> alignX, alignY;
        auto scanAlign = [&](const QVector<QPointF>& tVec) {
            for (const QPointF& target : tVec) {
                const double dx = std::abs(raw.x() - target.x());
                const double dy = std::abs(raw.y() - target.y());
                if (dx < bestX) {
                    bestX = dx;
                    alignX = target;
                }
                if (dy < bestY) {
                    bestY = dy;
                    alignY = target;
                }
            }
        };
        scanAlign(primaryTargets);
        scanAlign(midpointTargets);
        if (alignX) {
            result.point.setX(alignX->x());
            result.guides.append({*alignX, QPointF(alignX->x(), result.point.y()), QString(), false, SmartGuideKind::Align});
        }
        if (alignY) {
            result.point.setY(alignY->y());
            result.guides.append({*alignY, QPointF(result.point.x(), alignY->y()), QString(), false, SmartGuideKind::Align});
        }
    }

    return result;
}

} // namespace finily
