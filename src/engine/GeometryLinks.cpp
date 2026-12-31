#include "GeometryEngine.h"
#include "GeometryInternal.h"
#include "RegionGeometry.h"

#include "core/ShapeProtocols.h"
#include "core/Utils.h"

#include <QHash>
#include <QPainterPath>
#include <QPointF>
#include <QPolygonF>
#include <QSet>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>

namespace finily {
using namespace geometry_detail;

namespace {
void setRegionPath(ShapeItem& region, const QPainterPath& chosen) {
    region.vertices.clear();
    region.shadeContourStarts.clear();
    // One start point, followed by cubic control pairs and their endpoints.
    // Straight edges use their endpoints as controls and stay exact.
    region.vertices.append(chosen.elementAt(0));
    for (int i = 1; i < chosen.elementCount(); ++i) {
        const auto element = chosen.elementAt(i);
        if (element.isMoveTo()) {
            region.shadeContourStarts.append(int(region.vertices.size()));
            region.vertices.append(element);
        } else if (element.isLineTo()) {
            const QPointF previous = region.vertices.back();
            region.vertices.append({previous, QPointF(element), QPointF(element)});
        } else {
            region.vertices.append({QPointF(element), QPointF(chosen.elementAt(i + 1)),
                                    QPointF(chosen.elementAt(i + 2))});
            i += 2;
        }
    }
    region.bounds = computeShapeBounds(region);
}

std::optional<QPointF> interiorPoint(const QPainterPath& path) {
    const auto box = path.boundingRect();
    const auto polygons = path.toSubpathPolygons();
    for (double row : {.5, .25, .75, .125, .375, .625, .875}) {
        const double y = box.top() + row * box.height();
        QVector<double> cuts;
        for (const auto& polygon : polygons) {
            for (qsizetype i = 1; i < polygon.size(); ++i) {
                const auto a = polygon[i - 1], b = polygon[i];
                if ((a.y() > y) != (b.y() > y))
                    cuts.append(a.x() + (b.x() - a.x()) * (y - a.y()) / (b.y() - a.y()));
            }
        }
        std::sort(cuts.begin(), cuts.end());
        for (qsizetype i = 1; i < cuts.size(); ++i) {
            const QPointF p((cuts[i - 1] + cuts[i]) * .5, y);
            if (path.contains(p)) return p;
        }
    }
    return {};
}

RegionFace regionAt(QPointF point, const QVector<ShapeItem>& shapes, const QHash<QString, int>& boundary = {}) {
    QVector<RegionOutline> outlines;
    for (const auto& shape : shapes)
        if (shape.vertices.size() >= 2 && shape.kind != ShapeKind::ShadedRegion
            && (boundary.isEmpty() || boundary.contains(shape.id)))
            for (const auto& outline : shapeOutlines(shape))
                outlines.append({outline, shape.size * .5, shape.id});
    return closedFaceAt(point, outlines, boundary);
}

bool isVertexAngleShape(const ShapeItem& shape) {
    return shape.kind == ShapeKind::AngleMarker || shape.kind == ShapeKind::RightAngle;
}

bool hasAttachableEnds(const ShapeItem& shape) {
    return shape.kind == ShapeKind::Line || shape.kind == ShapeKind::Curve || shape.kind == ShapeKind::Brace
        || (shape.kind == ShapeKind::Polyline && !shape.closed) || isVertexAngleShape(shape);
}

constexpr double kAngleRoom = 0.98; // un ángulo puede llegar casi hasta la punta de su lado más corto
constexpr int centerAnchor = -1;
constexpr int ovalAnchor = -2;
constexpr int curveAnchor = -3;
bool isOval(const ShapeItem& shape) {
    return shape.kind == ShapeKind::Circle || shape.kind == ShapeKind::Ellipse;
}
bool hasCenterAnchor(const ShapeItem& shape) {
    return isOval(shape) || shape.kind == ShapeKind::Rectangle;
}
double circleDirection(const ShapeItem& shape) {
    const auto radius = shape.vertices[1] - shape.vertices[0];
    return std::atan2(radius.y(), radius.x());
}

std::optional<QPointF> attachmentPoint(const ShapeItem& target, const ShapeAttachment& attachment) {
    if (target.vertices.size() < 2) return {};
    if (attachment.edge == centerAnchor) {
        if (hasCenterAnchor(target)) return ovalBounds(target).center();
        if (target.kind == ShapeKind::Polyline && target.closed) return shapeGeometryBounds(target).center();
        return {};
    }
    if (attachment.edge == ovalAnchor) {
        // Lasso rotation represents an ellipse as 128 points in angular order.
        if (target.kind == ShapeKind::Polyline && target.closed && target.vertices.size() == 128) {
            constexpr double turn = 2 * std::numbers::pi;
            const double angle = std::fmod(std::fmod(attachment.position, turn) + turn, turn);
            const double edge = angle / turn * target.vertices.size();
            const int from = int(edge) % target.vertices.size();
            return target.vertices[from] + (target.vertices[(from + 1) % target.vertices.size()]
                                            - target.vertices[from]) * (edge - std::floor(edge));
        }
        if (!isOval(target)) return {};
        const auto box = ovalBounds(target);
        const double angle = attachment.position + (target.kind == ShapeKind::Circle ? circleDirection(target) : 0);
        return box.center() + QPointF(std::cos(angle) * box.width() * .5, std::sin(angle) * box.height() * .5);
    }
    if (attachment.edge == curveAnchor)
        return shapePath(target).pointAtPercent(attachment.position);
    const auto outlines = shapeOutlines(target);
    int edge = attachment.edge;
    for (const auto& outline : outlines) {
        if (edge >= 0 && edge + 1 < outline.size())
            return outline[edge] + (outline[edge + 1] - outline[edge]) * attachment.position;
        edge -= std::max<qsizetype>(0, outline.size() - 1);
    }
    return {};
}

std::optional<ShapeAttachment> nearestAttachment(const QVector<ShapeItem>& shapes, qsizetype source, int vertex) {
    const auto& connector = shapes[source];
    const auto point = connector.vertices[vertex];
    double nearest = std::numeric_limits<double>::infinity();
    std::optional<ShapeAttachment> result;
    for (qsizetype i = 0; i < shapes.size(); ++i) {
        const auto& target = shapes[i];
        // References between connectors follow creation order to keep the graph acyclic.
        if (i == source || (i > source && hasAttachableEnds(target))
            || target.kind == ShapeKind::ShadedRegion || target.vertices.size() < 2 || target.id.isEmpty())
            continue;
        const double reach = std::min(3.0, 1.0 + (connector.size + target.size) * .5);
        if (!target.bounds.adjusted(-reach, -reach, reach, reach).contains(point))
            continue;
        auto consider = [&](QPointF candidate, int edge, double position) {
            const double d = length(candidate - point);
            if (d <= reach && d < nearest - 1e-8) {
                result = ShapeAttachment{vertex, target.id, edge, position};
                nearest = d;
            }
        };
        if (hasCenterAnchor(target))
            consider(ovalBounds(target).center(), centerAnchor, 0);
        if (isOval(target)) {
            if (const auto p = closestOutlinePoint(target, point)) {
                const auto box = ovalBounds(target);
                const auto delta = *p - box.center();
                if (!box.isEmpty()) {
                    const double angle = std::atan2(delta.y() / box.height(), delta.x() / box.width());
                    consider(*p, ovalAnchor, angle - (target.kind == ShapeKind::Circle ? circleDirection(target) : 0));
                }
            }
        } else if (target.kind == ShapeKind::Curve || target.kind == ShapeKind::Brace) {
            const auto path = shapePath(target);
            double bestT = 0, bestDistance = std::numeric_limits<double>::infinity();
            for (int sample = 0; sample <= 32; ++sample) {
                const double t = sample / 32.0;
                const double d = length(path.pointAtPercent(t) - point);
                if (d < bestDistance) { bestT = t; bestDistance = d; }
            }
            double low = std::max(0.0, bestT - 1 / 32.0), high = std::min(1.0, bestT + 1 / 32.0);
            for (int step = 0; step < 20; ++step) {
                const double a = (2 * low + high) / 3, b = (low + 2 * high) / 3;
                if (length(path.pointAtPercent(a) - point) < length(path.pointAtPercent(b) - point)) high = b;
                else low = a;
            }
            const double t = (low + high) * .5;
            consider(path.pointAtPercent(t), curveAnchor, t);
            consider(path.pointAtPercent(0), curveAnchor, 0);
            consider(path.pointAtPercent(1), curveAnchor, 1);
        } else {
            int edge = 0;
            for (const auto& outline : shapeOutlines(target)) {
                for (qsizetype j = 1; j < outline.size(); ++j, ++edge) {
                    const auto a = outline[j - 1], b = outline[j];
                    const auto delta = b - a;
                    if (dot(delta, delta) <= 1e-12) continue;
                    const double t = std::clamp(dot(point - a, delta) / dot(delta, delta), 0.0, 1.0);
                    consider(a + delta * t, edge, t);
                }
            }
        }
    }
    return result;
}

void bindEndpoints(QVector<ShapeItem>& shapes, qsizetype index, const ShapeItem* before = nullptr,
                   const QSet<QString>& edited = {}) {
    auto& shape = shapes[index];
    if (!hasAttachableEnds(shape) || shape.vertices.size() < 2) return;
    if (isVertexAngleShape(shape) && shape.vertices.size() == 3) {
        QVector<ShapeAttachment> attachments;
        for (int vertex : {0, 1, 2}) {
            if (before && vertex < before->vertices.size()) {
                const auto old = std::find_if(before->attachments.cbegin(), before->attachments.cend(),
                                             [&](const auto& link) { return link.vertex == vertex; });
                if (shape.vertices[vertex] == before->vertices[vertex] || (old != before->attachments.cend() && edited.contains(old->targetId))) {
                    if (old != before->attachments.cend()) attachments.append(*old);
                    continue;
                }
            }
            if (auto link = nearestAttachment(shapes, index, vertex)) attachments.append(*link);
        }
        shape.attachments = attachments;
        shape.attachmentsKnown = true;
        return;
    }
    QVector<ShapeAttachment> attachments;
    for (int vertex : {0, int(shape.vertices.size() - 1)}) {
        if (before && vertex < before->vertices.size()) {
            const auto old = std::find_if(before->attachments.cbegin(), before->attachments.cend(),
                                         [&](const auto& link) { return link.vertex == vertex; });
            if (shape.vertices[vertex] == before->vertices[vertex] || (old != before->attachments.cend() && edited.contains(old->targetId))) {
                if (old != before->attachments.cend()) attachments.append(*old);
                continue;
            }
        }
        if (auto link = nearestAttachment(shapes, index, vertex)) attachments.append(*link);
    }
    shape.attachments = attachments;
    shape.attachmentsKnown = true;
}

bool sameGeometry(const ShapeItem& a, const ShapeItem& b) {
    return a.kind == b.kind && a.vertices == b.vertices && a.closed == b.closed && a.size == b.size;
}
}

std::optional<ShapeItem> shadedRegionAt(const QPointF& point, const QVector<ShapeItem>& shapes,
                                      const QColor& color, ShadePattern pattern) {
    const auto face = regionAt(point, shapes);
    if (face.path.isEmpty()) return {};
    ShapeItem region;
    region.kind = ShapeKind::ShadedRegion;
    region.closed = true;
    region.color = color;
    region.shadePattern = pattern;
    region.shadeBoundary = face.boundary;
    region.shadeProbe = point;
    setRegionPath(region, face.path);
    return region;
}

std::optional<ShapeItem> shadedRegionForShape(const ShapeItem& shape, const QColor& color, ShadePattern pattern) {
    if (!canFillShape(shape))
        return {};
    const auto point = interiorPoint(shapePath(shape));
    return point ? shadedRegionAt(*point, {shape}, color, pattern) : std::nullopt;
}

void attachNewShape(QVector<ShapeItem>& shapes) {
    if (shapes.isEmpty()) return;
    bindEndpoints(shapes, shapes.size() - 1);
    const auto replacement = shapes.back().id;
    QSet<QString> present;
    for (const auto& shape : std::as_const(shapes)) present.insert(shape.id);
    for (auto& fill : shapes) {
        if (fill.shadeVisible || fill.shadeBoundary.size() < 2 || fill.shadeBoundary.contains(replacement)) continue;
        QString missing;
        for (auto it = fill.shadeBoundary.keyBegin(); it != fill.shadeBoundary.keyEnd(); ++it) {
            if (present.contains(*it)) continue;
            if (!missing.isEmpty()) { missing.clear(); break; }
            missing = *it;
        }
        if (missing.isEmpty()) continue;
        auto boundary = fill.shadeBoundary;
        const int side = boundary.take(missing);
        for (int direction : {side, ((side & 1) << 1) | ((side & 2) >> 1)}) {
            boundary.insert(replacement, direction);
            const auto face = regionAt(fill.shadeProbe, shapes, boundary);
            if (!face.path.contains(fill.shadeProbe)) continue;
            fill.shadeBoundary = boundary;
            fill.shadeVisible = true;
            setRegionPath(fill, face.path);
            break;
        }
    }
}

void initializeShapeLinks(QVector<ShapeItem>& shapes) {
    for (qsizetype i = 0; i < shapes.size(); ++i) {
        auto& shape = shapes[i];
        if (!shape.attachmentsKnown) bindEndpoints(shapes, i);
        if (shape.kind != ShapeKind::ShadedRegion || !shape.shadeBoundary.isEmpty()) continue;
        const auto savedPath = shapePath(shape);
        const auto point = interiorPoint(savedPath);
        if (!point) continue;
        const auto face = regionAt(*point, shapes);
        if (face.path == savedPath) {
            shape.shadeBoundary = face.boundary;
            shape.shadeProbe = *point;
        }
    }
}

void removeOrphanAngles(QVector<ShapeItem>& shapes, const QVector<ShapeItem>& removed, double zoom) {
    QSet<QString> gone;
    QVector<QPointF> corners;
    for (const ShapeItem& s : removed) {
        if (isAutoVertexAngle(s) || s.kind == ShapeKind::ShadedRegion)
            continue;
        gone.insert(s.id);
        corners += s.kind == ShapeKind::Rectangle ? getShapeHandles(s) : s.vertices;
    }
    const double reach = 6.0 / std::max(0.25, zoom);
    shapes.removeIf([&](const ShapeItem& s) {
        if (s.locked || s.baseLayer || !isAutoVertexAngle(s) || s.vertices.isEmpty())
            return false;
        if (std::any_of(s.attachments.cbegin(), s.attachments.cend(), [&](const auto& link) { return gone.contains(link.targetId); }))
            return true;
        // Los de pizarras antiguas no guardan sus lados: se reconocen por estar en la esquina.
        return s.attachments.size() < 3
            && std::any_of(corners.cbegin(), corners.cend(), [&](const QPointF& c) { return length(s.vertices.front() - c) <= reach; });
    });
}

bool setAutoAngleArm(ShapeItem& angle, const QVector<ShapeItem>& shapes, double arm) {
    if (!isAutoVertexAngle(angle) || angle.vertices.size() < 3)
        return false;
    const QPointF apex = angle.vertices[0];
    struct Side {
        ShapeAttachment* link;
        QPointF from, along; // extremos del lado en el sentido en que lo recorre el enlace
        QPointF direction;
    };
    QVector<Side> sides;
    double room = std::numeric_limits<double>::infinity();
    for (ShapeAttachment& link : angle.attachments) {
        if ((link.vertex != 1 && link.vertex != 2) || link.edge < 0)
            continue;
        const auto target = std::find_if(shapes.cbegin(), shapes.cend(), [&](const ShapeItem& s) { return s.id == link.targetId; });
        const QPointF arrow = angle.vertices[link.vertex] - apex;
        if (target == shapes.cend() || length(arrow) < 1e-6)
            return false;
        const auto a = attachmentPoint(*target, {link.vertex, link.targetId, link.edge, 0.0});
        const auto b = attachmentPoint(*target, {link.vertex, link.targetId, link.edge, 1.0});
        if (!a || !b)
            return false;
        const QPointF direction = arrow / length(arrow);
        room = std::min(room, std::max(dot(*a - apex, direction), dot(*b - apex, direction)));
        sides.append({&link, *a, *b - *a, direction});
    }
    if (sides.size() != 2 || room < 1e-3)
        return false;
    arm = std::min(arm, kAngleRoom * room);
    for (const Side& side : sides) {
        const QPointF end = apex + side.direction * arm;
        angle.vertices[side.link->vertex] = end;
        side.link->position = std::clamp(dot(end - side.from, side.along) / dot(side.along, side.along), 0.0, 1.0);
    }
    angle.bounds = computeShapeBounds(angle);
    return true;
}

bool updateShapeLinks(QVector<ShapeItem>& shapes, const QVector<ShapeItem>& original,
                      const QSet<QString>& edited) {
    QHash<QString, qsizetype> indices;
    QHash<QString, const ShapeItem*> before;
    for (const auto& shape : original) before.insert(shape.id, &shape);
    for (qsizetype i = 0; i < shapes.size(); ++i) indices.insert(shapes[i].id, i);
    QSet<QString> changedByGesture;
    for (qsizetype i = 0; i < shapes.size(); ++i) {
        const auto* old = before.value(shapes[i].id);
        if (old && edited.contains(shapes[i].id) && !sameGeometry(shapes[i], *old)) {
            bindEndpoints(shapes, i, old, edited);
            changedByGesture.insert(shapes[i].id);
        }
    }
    QSet<QString> changed;
    for (const auto& shape : original) if (!indices.contains(shape.id)) changed.insert(shape.id);
    bool dependentChanged = false;
    // Self-heal legacy angle markers that were saved with fewer than 3 vertex attachments
    // (e.g. only apex attached to edge 0) by binding all 3 vertices against `original`.
    for (qsizetype i = 0; i < shapes.size(); ++i) {
        auto& shape = shapes[i];
        if (!isVertexAngleShape(shape) || shape.vertices.size() != 3 || shape.attachments.size() >= 3)
            continue;
        if (edited.contains(shape.id))
            continue;
        qsizetype origIdx = -1;
        for (qsizetype oi = 0; oi < original.size(); ++oi) {
            if (original[oi].id == shape.id) {
                origIdx = oi;
                break;
            }
        }
        if (origIdx < 0)
            continue;
        QVector<ShapeAttachment> healed;
        for (int v = 0; v < 3; ++v) {
            if (auto link = nearestAttachment(original, origIdx, v))
                healed.append(*link);
        }
        if (healed.size() == 3) {
            shape.attachments = std::move(healed);
            shape.attachmentsKnown = true;
        }
    }
    // Closed figures are targets only. Connectors can depend on earlier connectors.
    for (int connectors = 0; connectors < 2; ++connectors) {
        for (auto& shape : shapes) {
            if (shape.kind == ShapeKind::ShadedRegion || hasAttachableEnds(shape) != bool(connectors)) continue;
            if (isVertexAngleShape(shape) && shape.vertices.size() == 3) {
                const int apexIdx = (shape.kind == ShapeKind::RightAngle) ? 1 : 0;
                const int armA = (shape.kind == ShapeKind::RightAngle) ? 0 : 1;
                const int armB = 2;
                const bool anyTargetChanged = std::any_of(shape.attachments.cbegin(), shape.attachments.cend(),
                    [&](const ShapeAttachment& link) {
                        return indices.contains(link.targetId)
                            && (changed.contains(link.targetId) || changedByGesture.contains(shape.id));
                    });
                if (anyTargetChanged) {
                    const ShapeItem* oldShape = before.value(shape.id);
                    // Si el propio ángulo viaja en la selección (se escala junto a la figura), su brazo ya viene
                    // escalado: usar el anterior lo dejaba del tamaño original y el arco quedaba diminuto.
                    const bool markerInGesture = edited.contains(shape.id);
                    const auto& refVerts = (!markerInGesture && oldShape && oldShape->vertices.size() == 3)
                        ? oldShape->vertices : shape.vertices;
                    const double origLenA = length(refVerts[armA] - refVerts[apexIdx]);
                    const double origLenB = length(refVerts[armB] - refVerts[apexIdx]);
                    double desiredArm = (origLenA > 1e-3 && origLenB > 1e-3)
                        ? 0.5 * (origLenA + origLenB)
                        : std::max(origLenA, origLenB);

                    std::optional<QPointF> resolved[3];
                    double edgeLenLimit = std::numeric_limits<double>::infinity();
                    const double edgeRatioLimit = (shape.kind == ShapeKind::RightAngle) ? 0.85 : 0.45;
                    auto resolveArmFallbackDir = [&](const ShapeItem& tgt, const ShapeAttachment& link, const QPointF& apexPt) -> std::optional<QPointF> {
                        if (link.edge < 0)
                            return std::nullopt;
                        const auto p0 = attachmentPoint(tgt, ShapeAttachment{link.vertex, link.targetId, link.edge, 0.0});
                        const auto p1 = attachmentPoint(tgt, ShapeAttachment{link.vertex, link.targetId, link.edge, 1.0});
                        if (!p0 || !p1)
                            return std::nullopt;
                        const double eLen = length(*p1 - *p0);
                        if (eLen > 1e-3)
                            edgeLenLimit = std::min(edgeLenLimit, eLen * edgeRatioLimit);
                        const QPointF cand = (length(*p0 - apexPt) >= length(*p1 - apexPt)) ? *p0 : *p1;
                        return (length(cand - apexPt) > 1e-4) ? std::optional<QPointF>(cand) : std::nullopt;
                    };

                    const ShapeAttachment* linkFor[3] = {nullptr, nullptr, nullptr};
                    for (const auto& link : shape.attachments) {
                        if (link.vertex < 0 || link.vertex >= 3)
                            continue;
                        const qsizetype target = indices.value(link.targetId, -1);
                        if (target < 0)
                            continue;
                        linkFor[link.vertex] = &link;
                        resolved[link.vertex] = attachmentPoint(shapes[target], link);
                        if (link.vertex != apexIdx && link.edge >= 0) {
                            const auto p0 = attachmentPoint(shapes[target], ShapeAttachment{link.vertex, link.targetId, link.edge, 0.0});
                            const auto p1 = attachmentPoint(shapes[target], ShapeAttachment{link.vertex, link.targetId, link.edge, 1.0});
                            if (p0 && p1) {
                                const double eLen = length(*p1 - *p0);
                                double ratio = edgeRatioLimit;
                                // Agrandado a mano: al mover la figura conserva lo que ocupaba de su lado.
                                if (const auto* was = before.value(link.targetId); was && isAutoVertexAngle(shape)) {
                                    const auto w0 = attachmentPoint(*was, {link.vertex, link.targetId, link.edge, 0.0});
                                    const auto w1 = attachmentPoint(*was, {link.vertex, link.targetId, link.edge, 1.0});
                                    if (oldShape && oldShape->vertices.size() == 3 && w0 && w1 && length(*w1 - *w0) > 1e-3)
                                        ratio = std::clamp(length(oldShape->vertices[link.vertex] - oldShape->vertices[apexIdx])
                                                               / length(*w1 - *w0), ratio, kAngleRoom);
                                }
                                if (eLen > 1e-3)
                                    edgeLenLimit = std::min(edgeLenLimit, eLen * ratio);
                            }
                        }
                    }

                    const QPointF newApex = resolved[apexIdx].value_or(shape.vertices[apexIdx]);
                    QPointF newA = resolved[armA].value_or(shape.vertices[armA] + (newApex - shape.vertices[apexIdx]));
                    QPointF newB = resolved[armB].value_or(shape.vertices[armB] + (newApex - shape.vertices[apexIdx]));

                    if (length(newA - newApex) < 1e-4 && linkFor[armA]) {
                        const qsizetype target = indices.value(linkFor[armA]->targetId, -1);
                        if (target >= 0) {
                            if (const auto fb = resolveArmFallbackDir(shapes[target], *linkFor[armA], newApex))
                                newA = *fb;
                        }
                    }
                    if (length(newB - newApex) < 1e-4 && linkFor[armB]) {
                        const qsizetype target = indices.value(linkFor[armB]->targetId, -1);
                        if (target >= 0) {
                            if (const auto fb = resolveArmFallbackDir(shapes[target], *linkFor[armB], newApex))
                                newB = *fb;
                        }
                    }

                    const double la = length(newA - newApex);
                    const double lb = length(newB - newApex);
                    if (la > 1e-4 && lb > 1e-4 && desiredArm > 1e-3) {
                        const double arm = std::min(desiredArm, edgeLenLimit);
                        newA = newApex + ((newA - newApex) / la) * arm;
                        newB = newApex + ((newB - newApex) / lb) * arm;
                    }

                    if (shape.vertices[apexIdx] != newApex || shape.vertices[armA] != newA || shape.vertices[armB] != newB) {
                        shape.vertices[apexIdx] = newApex;
                        shape.vertices[armA] = newA;
                        shape.vertices[armB] = newB;
                        shape.bounds = computeShapeBounds(shape);
                        dependentChanged = true;
                    }
                }
                const auto* old = before.value(shape.id);
                if (!old || !sameGeometry(shape, *old)) changed.insert(shape.id);
                continue;
            }
            if (shape.vertices.size() >= 2) {
                QPointF firstDelta, lastDelta;
                for (auto& link : shape.attachments) {
                    const qsizetype target = indices.value(link.targetId, -1);
                    if (target < 0 || link.vertex < 0 || link.vertex >= shape.vertices.size()
                        || (!changed.contains(link.targetId) && !changedByGesture.contains(shape.id))) continue;
                    const auto* oldTarget = before.value(link.targetId);
                    if (link.edge == ovalAnchor && oldTarget && oldTarget->kind == ShapeKind::Circle
                        && shapes[target].kind == ShapeKind::Ellipse) {
                        const auto* oldSource = before.value(shape.id);
                        if (oldSource && std::any_of(oldSource->attachments.cbegin(), oldSource->attachments.cend(),
                            [&](const auto& previous) {
                                return previous.vertex == link.vertex && previous.targetId == link.targetId
                                    && previous.edge == link.edge && previous.position == link.position;
                            })) link.position += circleDirection(*oldTarget);
                    }
                    if (const auto point = attachmentPoint(shapes[target], link)) {
                        const auto delta = *point - shape.vertices[link.vertex];
                        if (link.vertex == 0) firstDelta = delta;
                        if (link.vertex == shape.vertices.size() - 1) lastDelta = delta;
                    }
                }
                if (firstDelta != QPointF() || lastDelta != QPointF()) {
                    for (qsizetype i = 0; i < shape.vertices.size(); ++i) {
                        const double t = double(i) / (shape.vertices.size() - 1);
                        shape.vertices[i] += (1 - t) * firstDelta + t * lastDelta;
                    }
                    shape.bounds = computeShapeBounds(shape);
                    dependentChanged = true;
                }
            }
            const auto* old = before.value(shape.id);
            if (!old || !sameGeometry(shape, *old)) changed.insert(shape.id);
        }
    }
    for (auto& shape : shapes) {
        if (shape.shadeBoundary.isEmpty() || shape.locked) continue;
        const auto* old = before.value(shape.id);
        if (!old || !std::any_of(shape.shadeBoundary.keyBegin(), shape.shadeBoundary.keyEnd(),
                                  [&](const auto& id) { return changed.contains(id); })) continue;
        QPointF translation;
        for (auto it = shape.shadeBoundary.cbegin(); it != shape.shadeBoundary.cend(); ++it) {
            const auto* boundaryBefore = before.value(it.key());
            const auto index = indices.value(it.key(), -1);
            if (boundaryBefore && index >= 0)
                translation += shapes[index].bounds.center() - boundaryBefore->bounds.center();
        }
        const QPointF probe = edited.contains(shape.id)
            ? shape.shadeProbe
            : old->shadeProbe + translation / shape.shadeBoundary.size();
        auto face = regionAt(probe, shapes, shape.shadeBoundary);
        if (face.path.isEmpty()) {
            QHash<QString, int> flipped = shape.shadeBoundary;
            bool anyFlipped = false;
            for (auto it = flipped.begin(); it != flipped.end(); ++it) {
                if (edited.contains(it.key())) {
                    it.value() = ((it.value() & 1) << 1) | ((it.value() & 2) >> 1);
                    anyFlipped = true;
                }
            }
            if (anyFlipped) {
                auto retry = regionAt(probe, shapes, flipped);
                if (!retry.path.isEmpty()) {
                    shape.shadeBoundary = std::move(flipped);
                    face = std::move(retry);
                }
            }
        }
        shape.shadeVisible = !face.path.isEmpty();
        if (shape.shadeVisible) {
            setRegionPath(shape, face.path);
            shape.shadeProbe = face.path.contains(probe) ? probe : interiorPoint(face.path).value_or(probe);
        }
        dependentChanged = true;
    }
    const qsizetype beforeCount = shapes.size();
    shapes.erase(std::remove_if(shapes.begin(), shapes.end(), [&](const ShapeItem& shape) {
        if ((!isVertexAngleShape(shape) && !isEdgeMark(shape)) || shape.attachments.isEmpty())
            return false;
        return std::any_of(shape.attachments.cbegin(), shape.attachments.cend(),
                           [&](const ShapeAttachment& link) {
                               return !link.targetId.isEmpty() && !indices.contains(link.targetId);
                           });
    }), shapes.end());
    if (shapes.size() != beforeCount)
        dependentChanged = true;
    return dependentChanged;
}


} // namespace finily
