// Una figura con nombre lo conserva al editarla: el isósceles sigue isósceles, el cuadrado cuadrado…
// Solo «Escaleno» y «Libre» mueven cada vértice por su cuenta.

#include "GeometryInternal.h"
#include "engine/GeometryEngine.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace finily {
using namespace geometry_detail;
namespace {

enum class Rule { Free, Isosceles, Right, Equilateral, Square, Rectangle, Rhombus, Parallelogram,
                  IsoTrapezoid, RightTrapezoid, Kite, Regular };

struct FigureRule {
    Rule rule = Rule::Free;
    int pivot = 0; // punta del isósceles, vértice recto, primer vértice de una base o del eje
};

bool same(double a, double b, double tol) {
    return std::abs(a - b) <= tol * std::max(std::abs(a), std::abs(b));
}

QPointF unit(const QPointF& d) {
    const double len = length(d);
    return len > 1e-9 ? d / len : QPointF(1.0, 0.0);
}

double cross(const QPointF& a, const QPointF& b) {
    return a.x() * b.y() - a.y() * b.x();
}

QPointF mirrored(const QPointF& p, const QPointF& on, const QPointF& axis) {
    const QPointF d = p - on;
    return on + axis * (2.0 * dot(d, axis)) - d;
}

QPointF centroid(const QVector<QPointF>& v) {
    QPointF sum;
    for (const QPointF& p : v)
        sum += p;
    return sum / double(v.size());
}

std::optional<FigureRule> triangleRule(const QVector<QPointF>& v, int variant, double tol) {
    double side[3]; // el de enfrente de cada vértice
    for (int i = 0; i < 3; ++i)
        side[i] = length(v[(i + 1) % 3] - v[(i + 2) % 3]);
    if (std::min({side[0], side[1], side[2]}) < 1e-6)
        return std::nullopt;
    const bool all = same(side[0], side[1], tol) && same(side[1], side[2], tol) && same(side[2], side[0], tol);
    if ((variant < 0 || variant == 3) && all)
        return FigureRule{Rule::Equilateral};
    for (int i = 0; i < 3 && (variant < 0 || variant == 2); ++i)
        if (std::abs(dot(unit(v[(i + 1) % 3] - v[i]), unit(v[(i + 2) % 3] - v[i]))) <= tol)
            return FigureRule{Rule::Right, i};
    for (int i = 0; i < 3 && (variant < 0 || variant == 1); ++i)
        if (same(side[(i + 1) % 3], side[(i + 2) % 3], tol))
            return FigureRule{Rule::Isosceles, i};
    return std::nullopt;
}

std::optional<FigureRule> quadRule(const QVector<QPointF>& v, int variant, double tol) {
    QPointF e[4];
    double len[4];
    for (int i = 0; i < 4; ++i) {
        e[i] = v[(i + 1) % 4] - v[i];
        len[i] = length(e[i]);
        if (len[i] < 1e-6)
            return std::nullopt;
    }
    const auto right = [&](int i) { return std::abs(dot(unit(e[(i + 3) % 4]), unit(e[i]))) <= tol; };
    const auto parallel = [&](int a, int b) { return std::abs(cross(unit(e[a]), unit(e[b]))) <= tol; };
    const auto asked = [variant](int which) { return variant < 0 || variant == which; };
    const bool allRight = right(0) && right(1) && right(2) && right(3);
    const bool allEqual = same(len[0], len[1], tol) && same(len[1], len[2], tol) && same(len[2], len[3], tol) && same(len[3], len[0], tol);
    if (asked(1) && allRight && allEqual)
        return FigureRule{Rule::Square};
    if (asked(0) && allRight)
        return FigureRule{Rule::Rectangle};
    if (asked(2) && allEqual)
        return FigureRule{Rule::Rhombus};
    if (asked(3) && parallel(0, 2) && parallel(1, 3))
        return FigureRule{Rule::Parallelogram};
    for (int base = 0; base < 2; ++base) { // las bases son los lados base y base+2
        if (!parallel(base, base + 2))
            continue;
        if (asked(5) && ((right(base) && right((base + 3) % 4)) || (right(base + 1) && right(base + 2))))
            return FigureRule{Rule::RightTrapezoid, base};
        if (asked(4) && same(len[base + 1], len[(base + 3) % 4], tol))
            return FigureRule{Rule::IsoTrapezoid, base};
    }
    for (int axis = 0; axis < 2; ++axis)
        if (asked(7) && same(len[axis], len[(axis + 3) % 4], tol) && same(len[axis + 1], len[axis + 2], tol))
            return FigureRule{Rule::Kite, axis};
    return std::nullopt;
}

// Polígono regular, o estrella (radios alternos).
bool isRegular(const QVector<QPointF>& v, double tol) {
    const int n = int(v.size());
    const QPointF c = centroid(v);
    const int period = n >= 6 && n % 2 == 0 ? 2 : 1;
    const double turn = std::cos(2.0 * std::numbers::pi / n);
    for (int i = 0; i < n; ++i) {
        const QPointF a = v[i] - c, b = v[(i + 1) % n] - c;
        if (length(a) < 1e-6 || !same(length(a), length(v[(i + period) % n] - c), tol)
            || std::abs(dot(unit(a), unit(b)) - turn) > tol)
            return false;
    }
    return true;
}

FigureRule ruleOf(const ShapeItem& shape, double inferredTol = 0.004) {
    const auto& v = shape.vertices;
    constexpr double kNamed = 0.03; // con nombre dado se admite el redondeo de guardar o girar
    if (shape.kind == ShapeKind::Rectangle && v.size() >= 2) {
        if (parseTableSpec(shape.label))
            return {};
        const QRectF r = QRectF(v[0], v[1]).normalized();
        const bool square = shape.shapeVariant == 1 ? same(r.width(), r.height(), kNamed)
                                                    : shape.shapeVariant < 0 && same(r.width(), r.height(), inferredTol);
        return {square ? Rule::Square : Rule::Rectangle};
    }
    const auto find = [&](auto rule) -> FigureRule {
        if (shape.shapeVariant >= 0)
            if (const auto named = rule(v, shape.shapeVariant, kNamed))
                return *named;
        return rule(v, -1, inferredTol).value_or(FigureRule{});
    };
    if (shape.kind == ShapeKind::Triangle && v.size() == 3)
        return shape.shapeVariant == 0 ? FigureRule{} : find(triangleRule);
    if (shape.kind != ShapeKind::Polyline || !shape.closed)
        return {};
    if (v.size() == 4)
        return shape.shapeVariant == kFreeQuad ? FigureRule{} : find(quadRule);
    if (v.size() >= 5 && v.size() <= 12 && shape.shapeVariant != kFreePolygon && isRegular(v, kNamed * 0.5))
        return {Rule::Regular};
    return {};
}

// Crece o encoge entera, sin girar, con «fixed» quieto y el vértice lo más cerca posible del puntero.
void growFrom(QVector<QPointF>& v, int index, const QPointF& fixed, const QPointF& to) {
    const QPointF arm = v[index] - fixed;
    const double k = std::max(0.03, dot(to - fixed, arm) / std::max(1e-9, dot(arm, arm)));
    for (QPointF& p : v)
        p = fixed + (p - fixed) * k;
}

} // namespace

bool dragNamedFigureVertex(ShapeItem& shape, int index, const QPointF& to) {
    const FigureRule figure = ruleOf(shape);
    if (figure.rule == Rule::Free)
        return false;
    QVector<QPointF> v = shape.kind == ShapeKind::Rectangle ? getShapeHandles(shape) : shape.vertices;
    const int n = int(v.size());
    if (index < 0 || index >= n)
        return false;
    const int opposite = (index + 2) % 4, next = (index + 1) % n, previous = (index + n - 1) % n;

    switch (figure.rule) {
    case Rule::Free:
        return false;
    case Rule::Isosceles: {
        const int apex = figure.pivot, b = (apex + 1) % 3, c = (apex + 2) % 3;
        const QPointF middle = (v[b] + v[c]) * 0.5, base = unit(v[c] - v[b]), axis(-base.y(), base.x());
        if (index == apex) {
            v[apex] = middle + axis * dot(to - middle, axis);
        } else { // el otro extremo de la base hace de espejo
            v[index == b ? c : b] = mirrored(to, v[apex], axis);
            v[index] = to;
        }
        break;
    }
    case Rule::Right: {
        const int corner = figure.pivot;
        if (index == corner) {
            const int a = (corner + 1) % 3, b = (corner + 2) % 3;
            const QPointF alongA = unit(v[a] - v[corner]), alongB = unit(v[b] - v[corner]), moved = to - v[corner];
            v[a] += alongB * dot(moved, alongB);
            v[b] += alongA * dot(moved, alongA);
            v[corner] = to;
        } else { // el otro extremo se queda; la esquina se corre para seguir recta
            const int other = 3 - corner - index;
            const QPointF along = unit(v[corner] - v[other]);
            v[corner] = v[other] + along * dot(to - v[other], along);
            v[index] = to;
        }
        break;
    }
    case Rule::Square:
        growFrom(v, index, v[opposite], to);
        break;
    case Rule::Rectangle: {
        const QPointF fixed = v[opposite], a = unit(v[next] - fixed), b = unit(v[previous] - fixed), d = to - fixed;
        v[next] = fixed + a * dot(d, a);
        v[previous] = fixed + b * dot(d, b);
        v[index] = to;
        break;
    }
    case Rule::Rhombus: { // se alarga por esa diagonal, a los dos lados
        const QPointF c = centroid(v), axis = unit(v[index] - c);
        const double reach = std::max(length(v[index] - c) * 0.03, dot(to - c, axis));
        v[index] = c + axis * reach;
        v[opposite] = c - axis * reach;
        break;
    }
    case Rule::Parallelogram: { // el lado de enfrente (el más tumbado) hace de base
        const QPointF fixed = v[opposite], byNext = unit(v[next] - fixed), byPrevious = unit(v[previous] - fixed);
        const bool baseIsNext = std::abs(byNext.x()) >= std::abs(byPrevious.x());
        const int base = baseIsNext ? next : previous, moves = baseIsNext ? previous : next;
        v[moves] = to + fixed - v[base];
        v[index] = to;
        break;
    }
    case Rule::IsoTrapezoid: {
        const int a = figure.pivot; // bases: a–a+1 y a+2–a+3
        const QPointF base = unit(v[a + 1] - v[a]), axis(-base.y(), base.x());
        const int partner = index == a ? a + 1 : index == a + 1 ? a : index == a + 2 ? (a + 3) % 4 : a + 2;
        v[partner] = mirrored(to, (v[a] + v[a + 1]) * 0.5, axis);
        v[index] = to;
        break;
    }
    case Rule::RightTrapezoid: {
        const int a = figure.pivot;
        const QPointF base = unit(v[a + 1] - v[a]), up(-base.y(), base.x());
        const int partner = index == a ? a + 1 : index == a + 1 ? a : index == a + 2 ? (a + 3) % 4 : a + 2;
        const int across = partner == next ? previous : next; // el del otro lado, por la pata
        const QPointF moved = to - v[index];
        const bool straightLeg = std::abs(dot(unit(v[across] - v[index]), base)) <= 0.03;
        v[partner] += up * dot(moved, up);
        if (straightLeg)
            v[across] += base * dot(moved, base);
        v[index] = to;
        break;
    }
    case Rule::Kite: {
        const QPointF on = v[figure.pivot], axis = unit(v[figure.pivot + 2] - on);
        if (index % 2 == figure.pivot) {
            v[index] = on + axis * dot(to - on, axis);
        } else {
            v[opposite] = mirrored(to, on, axis);
            v[index] = to;
        }
        break;
    }
    case Rule::Equilateral:
    case Rule::Regular: { // quieto lo de enfrente: el lado (impares) o el vértice (pares)
        const QPointF fixed = n % 2 ? (v[(index + n / 2) % n] + v[(index + n / 2 + 1) % n]) * 0.5 : v[(index + n / 2) % n];
        growFrom(v, index, fixed, to);
        break;
    }
    }
    if (shape.kind == ShapeKind::Rectangle) {
        const QRectF r = QRectF(v[index], v[opposite]).normalized();
        v = {r.topLeft(), r.bottomRight()};
    }
    shape.vertices = v;
    return true;
}

bool scalesOnlyEvenly(const ShapeItem& shape, bool horizontal) {
    if (shape.kind == ShapeKind::Circle || shape.kind == ShapeKind::Sector || shape.kind == ShapeKind::Arc)
        return true;
    const Rule rule = ruleOf(shape).rule;
    if (rule == Rule::Free)
        return false;
    ShapeItem stretched = shape;
    for (QPointF& p : stretched.vertices)
        horizontal ? p.setX(p.x() * 1.4) : p.setY(p.y() * 1.4);
    // Estirada tiene que seguir siendo lo que era.
    if (stretched.kind == ShapeKind::Rectangle)
        return rule == Rule::Square;
    return ruleOf(stretched).rule != rule;
}

bool canTurnShape(const ShapeItem& shape) {
    if (shape.locked || parseTableSpec(shape.label))
        return false;
    switch (shape.kind) {
    case ShapeKind::Triangle:
    case ShapeKind::Rectangle:
    case ShapeKind::Ellipse:
    case ShapeKind::Sector:
    case ShapeKind::Arc:
    case ShapeKind::Polyline:
    case ShapeKind::Line:
    case ShapeKind::Curve:
    case ShapeKind::Brace:
        return true;
    default:
        return false;
    }
}

double steadyTurn(const ShapeItem& shape, double angle, double step, double pull) {
    // Se mide por el lado más largo: queda recto respecto a la hoja, no respecto a cómo estaba.
    const auto v = shape.kind == ShapeKind::Rectangle ? getShapeHandles(shape) : shape.vertices;
    const bool closed = shape.kind != ShapeKind::Sector && shape.kind != ShapeKind::Arc;
    QPointF longest;
    if (shape.kind == ShapeKind::Curve && v.size() > 1)
        longest = v.back() - v.front(); // en una curva lo que se ve recto es la cuerda
    else if (shape.kind != ShapeKind::Ellipse)
        for (qsizetype i = 0; i + (closed ? 0 : 1) < v.size(); ++i)
            if (const QPointF side = v[(i + 1) % v.size()] - v[i]; length(side) > length(longest) + 1e-6)
                longest = side;
    // Antes que nada, cualquier lado que quede horizontal o vertical: la base de un isósceles alto no es el más largo.
    if (shape.kind == ShapeKind::Triangle || (shape.kind == ShapeKind::Polyline && shape.closed && v.size() <= 12)) {
        constexpr double quarter = std::numbers::pi / 2.0;
        double turn = angle, off = pull;
        bool found = false;
        for (qsizetype i = 0; i < v.size(); ++i) {
            const QPointF side = v[(i + 1) % v.size()] - v[i];
            if (length(side) < length(longest) * 0.15)
                continue;
            const double at = std::atan2(side.y(), side.x());
            const double level = std::round((at + angle) / quarter) * quarter - at;
            if (std::abs(level - angle) <= off) {
                off = std::abs(level - angle);
                turn = level;
                found = true;
            }
        }
        if (found)
            return turn;
    }
    const double now = length(longest) > 1e-6 ? std::atan2(longest.y(), longest.x()) : 0.0;
    const double wanted = std::round((now + angle) / step) * step - now;
    return std::abs(wanted - angle) <= pull ? wanted : angle;
}

} // namespace finily
