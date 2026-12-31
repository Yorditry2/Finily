#include "GeometryEngine.h"
#include "GeometryInternal.h"
#include "RegionGeometry.h"

#include <QFontMetricsF>
#include <QHash>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QPolygonF>
#include <QScopeGuard>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <numbers>

namespace finily {
using namespace geometry_detail;
namespace {

QVector<QPointF> radicalSpine(const ShapeItem& shape) {
    if (shape.vertices.size() < 3)
        return {};
    const auto base = shape.vertices[0];
    const auto roof = shape.vertices[1];
    const double h = std::max(1.0, std::abs(base.y() - roof.y()));
    const double direction = base.y() >= roof.y() ? 1.0 : -1.0;
    const QPointF tick = base + QPointF(-h * 0.23, -direction * h * 0.36);
    return {tick + QPointF(-h * 0.13, direction * h * 0.08),
            tick,
            base,
            roof,
            QPointF(shape.vertices[2].x(), roof.y())};
}
struct ArcGeometry {
    QPointF center;
    double radius;
    double startDegrees;
    double sweepDegrees;

    QRectF circle() const {
        return {center - QPointF(radius, radius), QSizeF(2 * radius, 2 * radius)};
    }

    QPointF midpoint(double offset = 0) const {
        const double direction = (startDegrees + sweepDegrees / 2) * std::numbers::pi / 180;
        return center + (radius + offset) * QPointF(std::cos(direction), -std::sin(direction));
    }
};

std::optional<ArcGeometry> arcGeometry(const ShapeItem& shape) {
    if (shape.vertices.size() < 3)
        return {};
    const auto center = shape.vertices[0];
    const QPointF first = shape.vertices[1] - center, second = shape.vertices[2] - center;
    const double radius = length(first);
    const double otherLength = length(second);
    if (radius <= 1e-8 || otherLength <= 1e-8)
        return {};
    const double start = std::atan2(-first.y(), first.x()) * 180 / std::numbers::pi;
    const double end = std::atan2(-second.y(), second.x()) * 180 / std::numbers::pi;
    if (shape.kind == ShapeKind::AngleMarker)
        return ArcGeometry{center, .32 * std::min(radius, otherLength), start, std::remainder(end - start, 360)};
    const double sweep = std::fmod(end - start + 360, 360);
    return ArcGeometry{center, radius, start, sweep};
}

QFont measurementFont(const ShapeItem& shape) {
    QFont font(QStringLiteral("Sans Serif"));
    font.setPixelSize(std::clamp(qRound(12 + shape.size), 14, 28));
    return font;
}

struct ShapeMeasurement {
    QString text;
    QRectF bounds;
};

} // namespace

namespace {

QPainterPath buildPhysicsSpringPath(const ShapeItem& shape) {
    QPainterPath path;
    if (shape.vertices.size() < 2)
        return path;
    const QPointF a = shape.vertices[0];
    const QPointF b = shape.vertices[1];
    const QPointF d = b - a;
    const double len = length(d);
    if (len < 1e-3)
        return path;
    if (len < 16.0) {
        path.moveTo(a);
        path.lineTo(b);
        return path;
    }
    const QPointF u = d / len;
    const QPointF n(-u.y(), u.x());
    const double stub = std::min(len * 0.14, 14.0);
    const double coilSpan = std::max(4.0, len - 2.0 * stub);
    const int coils = std::clamp(qRound(coilSpan / 13.0), 4, 14);
    const double amp = std::clamp(shape.size * 3.0 + 6.0, 9.0, 16.0);
    const QPointF start = a + u * stub;
    const QPointF end = b - u * stub;
    const double step = coilSpan / (coils * 2.0);
    path.moveTo(a);
    path.lineTo(start);
    for (int i = 1; i < coils * 2; ++i) {
        const double side = (i % 2 == 1) ? 1.0 : -1.0;
        path.lineTo(start + u * (i * step) + n * (side * amp));
    }
    path.lineTo(end);
    path.lineTo(b);
    return path;
}

QPainterPath buildCongruenceMarkPath(const ShapeItem& shape, bool* outFilled = nullptr) {
    if (outFilled)
        *outFilled = false;
    QPainterPath path;
    if (shape.vertices.size() < 2)
        return path;
    const QPointF a = shape.vertices[0];
    const QPointF b = shape.vertices[1];
    const QPointF d = b - a;
    const double len = length(d);
    if (len < 1e-3)
        return path;
    const QPointF u = d / len;
    const QPointF n(-u.y(), u.x());
    const QPointF mid = (a + b) * 0.5;
    const EdgeMarkKind kind = parseEdgeMark(shape.label);
    const double amp = std::min(len * 0.32, std::clamp(shape.size * 1.45 + 2.2, 4.0, 8.2));

    if (kind == EdgeMarkKind::Zigzag) {
        // Serrucho: dientes de sierra nítidos a lo largo de toda la longitud [a, b]
        const double halfSpan = std::max(8.0, len * 0.5);
        const int teeth = std::clamp(qRound((2.0 * halfSpan) / 9.0), 2, 32);
        const QPointF start = mid - u * halfSpan;
        const double step = (2.0 * halfSpan) / (teeth * 2.0);
        path.moveTo(start);
        for (int i = 1; i <= teeth * 2; ++i) {
            const double side = (i % 2 == 1) ? ((i % 4 == 1) ? 1.0 : -1.0) : 0.0;
            path.lineTo(start + u * (i * step) + n * (side * amp));
        }
        return path;
    }
    if (kind == EdgeMarkKind::Spring) {
        // Resorte / ondas arqueadas suaves a lo largo de toda la longitud [a, b]
        const double halfSpan = std::max(8.0, len * 0.5);
        const int coils = std::clamp(qRound((2.0 * halfSpan) / 11.5), 2, 26);
        const QPointF start = mid - u * halfSpan;
        const double coilLen = (2.0 * halfSpan) / coils;
        path.moveTo(start);
        for (int i = 0; i < coils; ++i) {
            const QPointF c0 = start + u * (i * coilLen);
            const QPointF c1 = c0 + u * (coilLen * 0.5);
            const QPointF c2 = c0 + u * coilLen;
            path.quadTo(c0 + u * (coilLen * 0.25) + n * (amp * 1.05), c1);
            path.quadTo(c0 + u * (coilLen * 0.75) - n * (amp * 1.05), c2);
        }
        return path;
    }
    if (kind == EdgeMarkKind::Dot) {
        // Bolita / punto relleno centrado sobre la arista
        if (outFilled)
            *outFilled = true;
        const double r = std::min(len * 0.35, std::clamp(shape.size * 1.1 + 2.0, 3.4, 6.2));
        path.addEllipse(mid, r, r);
        return path;
    }
    if (kind == EdgeMarkKind::Divider) {
        // Punto divisor limpio estilo GeoGebra (círculo nítido sin antenas; núcleo contrastado en drawShape)
        if (outFilled)
            *outFilled = true;
        const double r = std::clamp(shape.size * 1.15 + 2.2, 3.8, 5.8);
        path.addEllipse(mid, r, r);
        return path;
    }
    if (kind == EdgeMarkKind::Hollow) {
        // Punto hueco (circulito sin rellenar): mismo tamaño que la bolita; drawShape lo rellena con fondo
        if (outFilled)
            *outFilled = false;
        const double r = std::min(len * 0.35, std::clamp(shape.size * 1.1 + 2.0, 3.4, 6.2));
        path.addEllipse(mid, r, r);
        return path;
    }
    if (kind == EdgeMarkKind::Wall || kind == EdgeMarkKind::WallFlip) {
        // Superficie rugosa / pared / piso de Física: rayado diagonal 45° a lo largo del tramo [a, b]
        const double side = (kind == EdgeMarkKind::WallFlip) ? -1.0 : 1.0;
        const double hatchLen = std::clamp(shape.size * 2.6 + 5.0, 7.5, 13.0);
        const double spacing = std::clamp(shape.size * 2.2 + 5.5, 7.5, 12.0);
        const int count = std::max(2, int(std::floor(len / spacing)));
        const double step = len / double(count);
        const QPointF hatchDir = (n * side - u * 0.75);
        const double hNorm = std::max(1e-6, length(hatchDir));
        const QPointF hVec = (hatchDir / hNorm) * hatchLen;
        for (int i = 0; i <= count; ++i) {
            const QPointF base = a + u * (i * step);
            path.moveTo(base);
            path.lineTo(base + hVec);
        }
        return path;
    }
    if (kind == EdgeMarkKind::Bar) {
        // Bultito / rectángulo delgado redondeado a lo largo de la arista (estirable con handles)
        if (outFilled)
            *outFilled = true;
        const double halfAlong = std::max(6.0, len * 0.48);
        const double halfAcross = std::clamp(shape.size * 0.95 + 1.4, 2.6, 4.8);
        QPainterPath local;
        local.addRoundedRect(QRectF(-halfAlong, -halfAcross, 2.0 * halfAlong, 2.0 * halfAcross),
                             halfAcross * 0.45, halfAcross * 0.45);
        const double angleDeg = std::atan2(u.y(), u.x()) * (180.0 / std::numbers::pi);
        QTransform xf;
        xf.translate(mid.x(), mid.y());
        xf.rotate(angleDeg);
        return xf.map(local);
    }
    if (kind == EdgeMarkKind::Tick1 || kind == EdgeMarkKind::Tick2 || kind == EdgeMarkKind::Tick3) {
        const int count = (kind == EdgeMarkKind::Tick3) ? 3 : (kind == EdgeMarkKind::Tick2 ? 2 : 1);
        const double gap = std::clamp(shape.size * 1.4 + 2.4, 4.0, 7.5);
        const double tilt = std::min(2.0, amp * 0.28); // ligera inclinación elegante estilo libro de geometría
        for (int i = 0; i < count; ++i) {
            const double offset = (i - (count - 1) * 0.5) * gap;
            const QPointF c = mid + u * offset;
            path.moveTo(c - n * amp - u * tilt);
            path.lineTo(c + n * amp + u * tilt);
        }
        return path;
    }
    if (kind == EdgeMarkKind::Parallel1 || kind == EdgeMarkKind::Parallel2) {
        const int count = (kind == EdgeMarkKind::Parallel2) ? 2 : 1;
        const double gap = std::clamp(shape.size * 1.5 + 3.0, 4.5, 8.5);
        const double wing = std::min(len * 0.30, std::clamp(shape.size * 1.6 + 2.6, 4.5, 9.0));
        for (int i = 0; i < count; ++i) {
            const double offset = (i - (count - 1) * 0.5) * gap;
            const QPointF tip = mid + u * (offset + wing * 0.45);
            const QPointF back = mid + u * (offset - wing * 0.45);
            path.moveTo(back + n * wing);
            path.lineTo(tip);
            path.lineTo(back - n * wing);
        }
        return path;
    }
    path.moveTo(a);
    path.lineTo(b);
    return path;
}

QString cleanMathFormula(QString expr) {
    expr = expr.trimmed();
    const QString lower = expr.toLower();
    for (const QString& prefix : {QStringLiteral("f(x)="), QStringLiteral("f(x) ="),
                                  QStringLiteral("y="), QStringLiteral("y =")}) {
        if (lower.startsWith(prefix)) {
            expr = expr.mid(prefix.size()).trimmed();
            break;
        }
    }
    int eq = expr.indexOf(QLatin1Char('='));
    if (eq >= 0 && eq < 8) {
        const QString lhs = expr.left(eq).trimmed().toLower();
        if (lhs == QStringLiteral("y") || lhs == QStringLiteral("f(x)") || lhs == QStringLiteral("g(x)"))
            expr = expr.mid(eq + 1).trimmed();
    }
    return expr;
}

struct MathEvalParser {
    const QString& s;
    int pos = 0;
    double xVal = 0.0;
    bool ok = true;

    void skipSpaces() {
        while (pos < s.size() && s[pos].isSpace())
            ++pos;
    }

    bool canStartImplicitFactor() {
        skipSpaces();
        if (pos >= s.size())
            return false;
        const QChar c = s[pos];
        return c == QLatin1Char('(') || c.isLetter();
    }

    double parseExpr() {
        double v = parseTerm();
        while (ok) {
            skipSpaces();
            if (pos < s.size() && (s[pos] == QLatin1Char('+') || s[pos] == QLatin1Char('-'))) {
                const QChar op = s[pos++];
                const double rhs = parseTerm();
                v = (op == QLatin1Char('+')) ? (v + rhs) : (v - rhs);
            } else {
                break;
            }
        }
        return v;
    }

    double parseTerm() {
        double v = parseUnary();
        while (ok) {
            skipSpaces();
            if (pos < s.size() && (s[pos] == QLatin1Char('*') || s[pos] == QLatin1Char('/'))) {
                const QChar op = s[pos++];
                const double rhs = parseUnary();
                v = (op == QLatin1Char('*')) ? (v * rhs) : (v / rhs);
            } else if (canStartImplicitFactor()) {
                const double rhs = parsePower();
                v *= rhs;
            } else {
                break;
            }
        }
        return v;
    }

    double parseUnary() {
        skipSpaces();
        if (pos < s.size() && (s[pos] == QLatin1Char('+') || s[pos] == QLatin1Char('-'))) {
            const QChar op = s[pos++];
            const double v = parseUnary();
            return (op == QLatin1Char('-')) ? -v : v;
        }
        return parsePower();
    }

    double parsePower() {
        double base = parsePrimary();
        skipSpaces();
        if (ok && pos < s.size() && s[pos] == QLatin1Char('^')) {
            ++pos;
            const double expVal = parseUnary();
            base = std::pow(base, expVal);
        }
        return base;
    }

    double parsePrimary() {
        skipSpaces();
        if (pos >= s.size()) {
            ok = false;
            return 0.0;
        }
        const QChar c = s[pos];
        if (c == QLatin1Char('(')) {
            ++pos;
            const double v = parseExpr();
            skipSpaces();
            if (pos >= s.size() || s[pos] != QLatin1Char(')')) {
                ok = false;
                return 0.0;
            }
            ++pos;
            return v;
        }
        if (c.isDigit() || c == QLatin1Char('.')) {
            const int start = pos;
            bool seenDot = false;
            while (pos < s.size() && (s[pos].isDigit() || (!seenDot && s[pos] == QLatin1Char('.')))) {
                if (s[pos] == QLatin1Char('.'))
                    seenDot = true;
                ++pos;
            }
            bool numOk = false;
            const double v = QStringView(s).mid(start, pos - start).toDouble(&numOk);
            if (!numOk) {
                ok = false;
                return 0.0;
            }
            return v;
        }
        if (c.isLetter()) {
            const int start = pos;
            while (pos < s.size() && s[pos].isLetter())
                ++pos;
            const QString ident = s.mid(start, pos - start).toLower();
            if (ident == QStringLiteral("x"))
                return xVal;
            if (ident == QStringLiteral("pi"))
                return std::numbers::pi;
            if (ident == QStringLiteral("e"))
                return std::numbers::e;

            auto evalFunc = [&](const QString& fn, double arg) -> std::optional<double> {
                if (fn == QStringLiteral("sin") || fn == QStringLiteral("sen")) return std::sin(arg);
                if (fn == QStringLiteral("cos")) return std::cos(arg);
                if (fn == QStringLiteral("tan") || fn == QStringLiteral("tg")) return std::tan(arg);
                if (fn == QStringLiteral("sqrt")) return std::sqrt(arg);
                if (fn == QStringLiteral("abs")) return std::abs(arg);
                if (fn == QStringLiteral("ln")) return std::log(arg);
                if (fn == QStringLiteral("log")) return std::log10(arg);
                if (fn == QStringLiteral("exp")) return std::exp(arg);
                return std::nullopt;
            };

            skipSpaces();
            if (pos < s.size() && s[pos] == QLatin1Char('(')) {
                ++pos;
                const double arg = parseExpr();
                skipSpaces();
                if (pos >= s.size() || s[pos] != QLatin1Char(')')) {
                    ok = false;
                    return 0.0;
                }
                ++pos;
                if (const auto res = evalFunc(ident, arg))
                    return *res;
                ok = false;
                return 0.0;
            }
            if (ident.endsWith(QLatin1Char('x')) && ident.size() > 1) {
                const QString fn = ident.left(ident.size() - 1);
                if (const auto res = evalFunc(fn, xVal))
                    return *res;
            }
            ok = false;
            return 0.0;
        }
        ok = false;
        return 0.0;
    }
};

bool evaluateMathFunction(const QString& cleanedExpr, double x, double& outY) {
    if (cleanedExpr.isEmpty())
        return false;
    MathEvalParser parser{cleanedExpr, 0, x, true};
    const double val = parser.parseExpr();
    parser.skipSpaces();
    if (!parser.ok || parser.pos != cleanedExpr.size())
        return false;
    outY = val;
    return true;
}

ShapeMeasurement measurement(const ShapeItem& shape) {
    const QFontMetricsF font(measurementFont(shape));
    QString text = shape.label;
    QPointF position;
    if (shape.kind == ShapeKind::AngleMarker) {
        const auto arc = arcGeometry(shape);
        if (!arc)
            return {};
        if (text.isEmpty()) {
            text = QString::number(std::abs(arc->sweepDegrees), 'f', 1);
            if (text.endsWith(QStringLiteral(".0")))
                text.chop(2);
            text.append(QChar(0x00b0));
        }
        position = arc->midpoint(font.height() * .65);
    } else if (shape.kind == ShapeKind::Line && shape.linePattern == LinePattern::Dimension
               && shape.vertices.size() >= 2 && !text.isEmpty()) {
        const auto delta = shape.vertices[1] - shape.vertices[0];
        const double span = length(delta);
        if (span <= 1e-8)
            return {};
        position = (shape.vertices[0] + shape.vertices[1]) / 2;
        if (font.horizontalAdvance(text) + 12 > span * .72)
            position += QPointF(delta.y(), -delta.x()) / span * font.height();
    } else {
        return {};
    }
    const QSizeF size(font.horizontalAdvance(text) + 4, font.height());
    return {text, QRectF(position - QPointF(size.width() / 2, size.height() / 2), size)};
}

double dimensionGapHalf(const ShapeItem& shape, double len, const QPointF& u, const ShapeMeasurement& label) {
    double gapHalf = (shape.dimensionGap >= 0.0)
        ? std::clamp(shape.dimensionGap, 0.0, len * 0.45)
        : std::min(len * 0.18, std::max(16.0, shape.size * 6.5));
    if (!label.text.isEmpty() && label.bounds.contains((shape.vertices[0] + shape.vertices[1]) * 0.5)) {
        gapHalf = std::max(gapHalf, (std::abs(u.x()) * label.bounds.width()
            + std::abs(u.y()) * label.bounds.height()) / 2 + 4);
    }
    return std::min(gapHalf, len * 0.46);
}

void drawMeasurement(QPainter& painter, const ShapeItem& shape, const ShapeMeasurement& label) {
    if (label.text.isEmpty())
        return;
    painter.setFont(measurementFont(shape));
    painter.setPen(shape.color);
    painter.drawText(label.bounds, Qt::AlignCenter, label.text);
}

} // namespace

geometry_detail::Solid3DGeometry geometry_detail::buildSolid3D(const ShapeItem& shape) {
    Solid3DGeometry g;
    if (shape.vertices.size() < 2) return g;
    const QRectF r = QRectF(shape.vertices[0], shape.vertices[1]).normalized();
    if (r.width() <= 1e-4 || r.height() <= 1e-4) return g;
    auto seg = [](QPainterPath& p, QPointF a, QPointF b) { p.moveTo(a); p.lineTo(b); };
    const double x = r.left(), y = r.top(), w = r.width(), h = r.height();
    auto P = [&](double fx, double fy) { return QPointF(x + w * fx, y + h * fy); };
    switch (shape.solidKind) {
    case 0: { // Cubo / Hexaedro
        const QPointF f0=P(0.0,0.28),f1=P(0.72,0.28),f2=P(0.72,1.0),f3=P(0.0,1.0);
        const QPointF b0=P(0.28,0.0),b1=P(1.0,0.0),b2=P(1.0,0.72),b3=P(0.28,0.72);
        seg(g.vis,f0,f1);seg(g.vis,f1,f2);seg(g.vis,f2,f3);seg(g.vis,f3,f0);
        seg(g.vis,f0,b0);seg(g.vis,f1,b1);seg(g.vis,f2,b2);seg(g.vis,b0,b1);seg(g.vis,b1,b2);
        seg(g.hid,f3,b3);seg(g.hid,b3,b0);seg(g.hid,b3,b2);
        g.vertices = {f0,f1,f2,f3,b0,b1,b2,b3,r.center()};
        break;
    }
    case 1: { // Prisma triangular
        const QPointF t0=P(0.5,0.0),t1=P(0.08,0.28),t2=P(0.92,0.28);
        const QPointF b0=P(0.5,0.72),b1=P(0.08,1.0),b2=P(0.92,1.0);
        seg(g.vis,t0,t1);seg(g.vis,t1,t2);seg(g.vis,t2,t0);
        seg(g.vis,t1,b1);seg(g.vis,t2,b2);seg(g.vis,b1,b2);
        seg(g.hid,t0,b0);seg(g.hid,b0,b1);seg(g.hid,b0,b2);
        g.vertices = {t0,t1,t2,b0,b1,b2};
        break;
    }
    case 2: { // Cilindro
        const double ry=std::min(h*0.16,w*0.24);
        const QRectF topR(x,y,w,ry*2.0), botR(x,y+h-ry*2.0,w,ry*2.0);
        g.vis.addEllipse(topR);
        seg(g.vis,QPointF(x,y+ry),QPointF(x,y+h-ry));
        seg(g.vis,QPointF(x+w,y+ry),QPointF(x+w,y+h-ry));
        g.vis.arcMoveTo(botR,180); g.vis.arcTo(botR,180,180);
        g.hid.arcMoveTo(botR,0); g.hid.arcTo(botR,0,180);
        g.vertices = {topR.center(), botR.center(), QPointF(x,y+ry), QPointF(x+w,y+ry), QPointF(x,y+h-ry), QPointF(x+w,y+h-ry)};
        break;
    }
    case 3: { // Cono
        const double ry=std::min(h*0.16,w*0.24);
        const QRectF botR(x,y+h-ry*2.0,w,ry*2.0);
        const QPointF apex=P(0.5,0.0);
        seg(g.vis,apex,QPointF(x,y+h-ry));
        seg(g.vis,apex,QPointF(x+w,y+h-ry));
        g.vis.arcMoveTo(botR,180); g.vis.arcTo(botR,180,180);
        g.hid.arcMoveTo(botR,0); g.hid.arcTo(botR,0,180);
        g.vertices = {apex, botR.center(), QPointF(x,y+h-ry), QPointF(x+w,y+h-ry)};
        break;
    }
    case 4: { // Esfera
        const double d=std::min(w,h);
        const QRectF sph(r.center().x()-d/2.0,r.center().y()-d/2.0,d,d);
        const QRectF eq(sph.left(),sph.center().y()-d*0.18,d,d*0.36);
        g.vis.addEllipse(sph);
        g.vis.arcMoveTo(eq,180); g.vis.arcTo(eq,180,180);
        g.hid.arcMoveTo(eq,0); g.hid.arcTo(eq,0,180);
        g.vertices = {sph.center(), QPointF(sph.center().x(), sph.top()), QPointF(sph.center().x(), sph.bottom()),
                      QPointF(sph.left(), sph.center().y()), QPointF(sph.right(), sph.center().y())};
        break;
    }
    case 5: { // Pirámide cuadrangular
        const QPointF apex=P(0.5,0.0);
        const QPointF b0=P(0.0,0.82),b1=P(0.68,1.0),b2=P(1.0,0.72),b3=P(0.32,0.58);
        seg(g.vis,apex,b0);seg(g.vis,apex,b1);seg(g.vis,apex,b2);
        seg(g.vis,b0,b1);seg(g.vis,b1,b2);
        seg(g.hid,apex,b3);seg(g.hid,b0,b3);seg(g.hid,b2,b3);
        g.vertices = {apex,b0,b1,b2,b3,(b0+b1+b2+b3)*0.25};
        break;
    }
    case 6: { // Tetraedro
        const QPointF apex=P(0.46,0.0),b0=P(0.0,0.86),b1=P(0.66,1.0),b2=P(1.0,0.68);
        seg(g.vis,apex,b0);seg(g.vis,apex,b1);seg(g.vis,apex,b2);
        seg(g.vis,b0,b1);seg(g.vis,b1,b2);
        seg(g.hid,b0,b2);
        g.vertices = {apex,b0,b1,b2,(b0+b1+b2)/3.0};
        break;
    }
    case 7: { // Octaedro
        const QPointF top=P(0.5,0.0),bot=P(0.5,1.0);
        const QPointF m0=P(0.0,0.52),m1=P(0.44,0.64),m2=P(1.0,0.48),m3=P(0.56,0.36);
        seg(g.vis,top,m0);seg(g.vis,top,m1);seg(g.vis,top,m2);
        seg(g.vis,bot,m0);seg(g.vis,bot,m1);seg(g.vis,bot,m2);
        seg(g.vis,m0,m1);seg(g.vis,m1,m2);
        seg(g.hid,top,m3);seg(g.hid,bot,m3);seg(g.hid,m0,m3);seg(g.hid,m2,m3);
        g.vertices = {top,bot,m0,m1,m2,m3,r.center()};
        break;
    }
    case 8: { // Tronco de cono
        const double ryB=std::min(h*0.15,w*0.22), ryT=ryB*0.62;
        const double tw=w*0.56, tx=x+(w-tw)*0.5;
        const QRectF topR(tx,y,tw,ryT*2.0), botR(x,y+h-ryB*2.0,w,ryB*2.0);
        g.vis.addEllipse(topR);
        seg(g.vis,QPointF(tx,y+ryT),QPointF(x,y+h-ryB));
        seg(g.vis,QPointF(tx+tw,y+ryT),QPointF(x+w,y+h-ryB));
        g.vis.arcMoveTo(botR,180); g.vis.arcTo(botR,180,180);
        g.hid.arcMoveTo(botR,0); g.hid.arcTo(botR,0,180);
        g.vertices = {topR.center(), botR.center(), QPointF(tx,y+ryT), QPointF(tx+tw,y+ryT), QPointF(x,y+h-ryB), QPointF(x+w,y+h-ryB)};
        break;
    }
    case 10: { // Semiesfera
        const double ry = std::min(h * 0.26, w * 0.25), base = y + h - ry;
        const QRectF dome(x, y, w, (base - y) * 2.0), rim(x, base - ry, w, ry * 2.0);
        g.vis.arcMoveTo(dome, 0); g.vis.arcTo(dome, 0, 180);
        g.vis.arcMoveTo(rim, 180); g.vis.arcTo(rim, 180, 180);
        g.hid.arcMoveTo(rim, 0); g.hid.arcTo(rim, 0, 180);
        g.vertices = {rim.center(), QPointF(rim.center().x(), y), QPointF(x, base), QPointF(x + w, base)};
        break;
    }
    case 11: { // Caja
        const QPointF f0=P(0.0,0.30),f1=P(0.78,0.30),f2=P(0.78,1.0),f3=P(0.0,1.0);
        const QPointF b0=P(0.22,0.0),b1=P(1.0,0.0),b2=P(1.0,0.70),b3=P(0.22,0.70);
        seg(g.vis,f0,f1);seg(g.vis,f1,f2);seg(g.vis,f2,f3);seg(g.vis,f3,f0);
        seg(g.vis,f0,b0);seg(g.vis,f1,b1);seg(g.vis,f2,b2);seg(g.vis,b0,b1);seg(g.vis,b1,b2);
        seg(g.hid,f3,b3);seg(g.hid,b3,b0);seg(g.hid,b3,b2);
        g.vertices = {f0,f1,f2,f3,b0,b1,b2,b3,r.center()};
        break;
    }
    default: { // 9: Tronco de pirámide
        const QPointF t0=P(0.20,0.14),t1=P(0.62,0.24),t2=P(0.80,0.08),t3=P(0.38,0.0);
        const QPointF b0=P(0.0,0.82),b1=P(0.68,1.0),b2=P(1.0,0.72),b3=P(0.32,0.58);
        seg(g.vis,t0,t1);seg(g.vis,t1,t2);seg(g.vis,t2,t3);seg(g.vis,t3,t0);
        seg(g.vis,t0,b0);seg(g.vis,t1,b1);seg(g.vis,t2,b2);
        seg(g.vis,b0,b1);seg(g.vis,b1,b2);
        seg(g.hid,t3,b3);seg(g.hid,b0,b3);seg(g.hid,b2,b3);
        g.vertices = {t0,t1,t2,t3,b0,b1,b2,b3};
        break;
    }
    }
    return g;
}

QPainterPath geometry_detail::shapePath(const ShapeItem& shape) {
    QPainterPath path;const auto& v=shape.vertices;
    if(v.isEmpty())return path;
    if(shape.kind==ShapeKind::ShadedRegion) {
        qsizetype start = 0;
        for (qsizetype contour = 0; contour <= shape.shadeContourStarts.size(); ++contour) {
            const qsizetype end = contour < shape.shadeContourStarts.size() ? shape.shadeContourStarts[contour] : v.size();
            path.moveTo(v[start]);
            for (qsizetype i = start + 1; i + 2 < end; i += 3) {
                if (v[i] == path.currentPosition() && v[i + 1] == v[i + 2])
                    path.lineTo(v[i + 2]);
                else
                    path.cubicTo(v[i], v[i + 1], v[i + 2]);
            }
            path.closeSubpath();
            start = end;
        }
        return path;
    }
    if(shape.kind==ShapeKind::Circle&&v.size()>=2) {
        const double r=length(v[1]-v[0]);path.addEllipse(v[0],r,r);return path;
    }
    if((shape.kind==ShapeKind::Ellipse||shape.kind==ShapeKind::Rectangle)&&v.size()>=2) {
        const QRectF rect=QRectF(v[0],v[1]).normalized();
        if(shape.kind==ShapeKind::Ellipse)path.addEllipse(rect);else path.addRect(rect);
        return path;
    }
    if (shape.kind == ShapeKind::Arc || shape.kind == ShapeKind::Sector || shape.kind == ShapeKind::AngleMarker) {
        if (const auto arc = arcGeometry(shape)) {
            if (shape.kind == ShapeKind::Sector)
                path.moveTo(arc->center);
            else
                path.arcMoveTo(arc->circle(), arc->startDegrees);
            path.arcTo(arc->circle(), arc->startDegrees, arc->sweepDegrees);
            if (shape.kind == ShapeKind::Sector)
                path.closeSubpath();
            else if (shape.kind == ShapeKind::AngleMarker && !isAutoVertexAngle(shape)) {
                path.moveTo(v[1]);
                path.lineTo(v[0]);
                path.lineTo(v[2]);
            }
        }
        return path;
    }
    if(shape.kind==ShapeKind::RightAngle&&v.size()>=3) {
        const auto a=v[0]-v[1],b=v[2]-v[1];const double la=length(a),lb=length(b);
        if(la<1e-8||lb<1e-8)return path;
        const double side=std::min(22.0,.35*std::min(la,lb));const auto u=a/la*side,w=b/lb*side;
        path.moveTo(v[1]+u);path.lineTo(v[1]+u+w);path.lineTo(v[1]+w);return path;
    }
    if(shape.kind==ShapeKind::Brace&&v.size()>=2) {
        const auto delta=v[1]-v[0];const double span=length(delta);if(span<1e-8)return path;
        const auto axis=delta/span;const QPointF normal(-axis.y(),axis.x());const double depth=std::min(28.0,span*.13);
        auto point=[&](double along,double across){return v[0]+delta*along+normal*(depth*across);};
        path.moveTo(v[0]);
        path.cubicTo(point(0,.5),point(.08,.5),point(.25,.5));
        path.cubicTo(point(.42,.5),point(.45,.5),point(.5,1));
        path.cubicTo(point(.55,.5),point(.58,.5),point(.75,.5));
        path.cubicTo(point(.92,.5),point(1,.5),v[1]);return path;
    }
    if(shape.kind==ShapeKind::Axes&&v.size()>=2) {
        const auto rect=QRectF(v[0],v[1]).normalized();const auto center=rect.center();
        path.moveTo(rect.left(),center.y());path.lineTo(rect.right(),center.y());
        path.moveTo(center.x(),rect.bottom());path.lineTo(center.x(),rect.top());
        const double extent=std::max(rect.width(),rect.height());if(extent<1e-8)return path;
        constexpr double unit=40.0;
        constexpr double tick=3.5;
        const double margin=std::min(10.0,std::min(rect.width(),rect.height())*.12);
        for(double x=unit;x<rect.width()/2-margin;x+=unit)for(double direction:{-1.0,1.0}) {
            path.moveTo(center.x()+direction*x,center.y()-tick);path.lineTo(center.x()+direction*x,center.y()+tick);
        }
        for(double y=unit;y<rect.height()/2-margin;y+=unit)for(double direction:{-1.0,1.0}) {
            path.moveTo(center.x()-tick,center.y()+direction*y);path.lineTo(center.x()+tick,center.y()+direction*y);
        }
        return path;
    }
    if(shape.kind==ShapeKind::Solid3D&&v.size()>=2) {
        const auto g = buildSolid3D(shape);
        path.addPath(g.vis);
        path.addPath(g.hid);
        return path;
    }
    if(shape.kind==ShapeKind::Curve&&v.size()>=3) {
        // v[1] lies directly ON the curve at t=0.5; derive quadratic Bezier control point.
        const QPointF ctrl = 2.0 * v[1] - 0.5 * (v[0] + v[2]);
        path.moveTo(v[0]);
        path.quadTo(ctrl, v[2]);
        return path;
    }
    const auto points=shape.kind==ShapeKind::Radical?radicalSpine(shape):v;
    if(points.isEmpty())return path;
    if (isPhysicsSpring(shape) && points.size() >= 2)
        return buildPhysicsSpringPath(shape);
    if (isEdgeMark(shape))
        return buildCongruenceMarkPath(shape);
    path.moveTo(points[0]);for(qsizetype i=1;i<points.size();++i)path.lineTo(points[i]);
    if(shape.kind==ShapeKind::Triangle||(shape.kind==ShapeKind::Polyline&&shape.closed))path.closeSubpath();
    return path;
}

namespace {
QPainterPath arrowPath(const ShapeItem& shape) {
    QPainterPath path;
    if(shape.kind==ShapeKind::Axes&&shape.vertices.size()>=2) {
        const auto rect=QRectF(shape.vertices[0],shape.vertices[1]).normalized();const auto center=rect.center();
        const double size=std::min(std::max(6.0,shape.size*3),std::min(rect.width(),rect.height())*.18);
        if(size<=0)return path;
        path.moveTo(rect.right(),center.y());path.lineTo(rect.right()-size,center.y()-size*.45);path.lineTo(rect.right()-size,center.y()+size*.45);path.closeSubpath();
        path.moveTo(center.x(),rect.top());path.lineTo(center.x()-size*.45,rect.top()+size);path.lineTo(center.x()+size*.45,rect.top()+size);path.closeSubpath();return path;
    }
    if (!supportsLineEnding(shape) || shape.vertices.size() < 2)
        return path;
    auto ending = shape.lineEnding;
    if (shape.linePattern == LinePattern::Arrow)
        ending = LineEnding::Arrow;
    else if (shape.linePattern == LinePattern::DoubleArrow)
        ending = LineEnding::DoubleArrow;
    if (ending == LineEnding::None)
        return path;
    auto head=[&](QPointF tip,QPointF previous) {
        auto axis=tip-previous;const double d=length(axis);if(d<1e-8)return;
        axis/=d;const QPointF normal(-axis.y(),axis.x());
        const double h=std::max(8.0,shape.size*4.0),w=h*.48;
        path.moveTo(tip);path.lineTo(tip-axis*h+normal*w);path.lineTo(tip-axis*h*.7);
        path.lineTo(tip-axis*h-normal*w);path.closeSubpath();
    };
    const auto& v=shape.vertices;
    if(shape.kind==ShapeKind::Curve&&v.size()>=3) {
        const QPointF ctrl = 2.0 * v[1] - 0.5 * (v[0] + v[2]);
        head(v[2], ctrl);
        if(ending==LineEnding::DoubleArrow) head(v[0], ctrl);
        return path;
    }
    qsizetype end=v.size()-2;
    while(end>=0&&length(v.back()-v[end])<1e-8)--end;
    if(end>=0)head(v.back(),v[end]);
    if(ending==LineEnding::DoubleArrow) {
        qsizetype start=1;while(start<v.size()&&length(v[start]-v.front())<1e-8)++start;
        if(start<v.size())head(v.front(),v[start]);
    }
    return path;
}
} // namespace

QRectF geometry_detail::ovalBounds(const ShapeItem& shape) {
    if (shape.kind == ShapeKind::Circle) {
        const double r = length(shape.vertices[1] - shape.vertices[0]);
        return {shape.vertices[0] - QPointF(r, r), QSizeF(r * 2, r * 2)};
    }
    return QRectF(shape.vertices[0], shape.vertices[1]).normalized();
}

QVector<QPolygonF> geometry_detail::shapeOutlines(const ShapeItem& shape) {
    if (shape.kind == ShapeKind::Axes) {
        const auto rect = QRectF(shape.vertices[0], shape.vertices[1]).normalized();
        const auto center = rect.center();
        // Graduations and arrowheads are annotations on the axes.
        return {QPolygonF{{rect.left(), center.y()}, {rect.right(), center.y()}},
                QPolygonF{{center.x(), rect.top()}, {center.x(), rect.bottom()}}};
    }
    if (shape.kind == ShapeKind::Circle || shape.kind == ShapeKind::Ellipse) {
        const auto oval = ovalBounds(shape);
        if (oval.isEmpty())
            return {};
        const double a = oval.width() * .5, b = oval.height() * .5;
        const double steps = std::numbers::pi * std::sqrt(std::max(a, b) / (contourJoinTolerance * .5));
        const int count = int(std::clamp(std::ceil(steps), 32.0, 1024.0));
        QPolygonF outline;
        outline.reserve(count + 1);
        for (int i = 0; i < count; ++i) {
            const double angle = 2 * std::numbers::pi * i / count;
            outline.append(oval.center() + QPointF(a * std::cos(angle), b * std::sin(angle)));
        }
        outline.append(outline.front());
        return {outline};
    }

    // Use the rendered centerline and flatten Béziers at a subpixel precision.
    constexpr double detail = 128.0;
    const auto origin = shape.vertices.front();
    QTransform scaled;
    scaled.scale(detail, detail);
    scaled.translate(-origin.x(), -origin.y());
    auto outlines = shapePath(shape).toSubpathPolygons(scaled);
    for (auto& outline : outlines)
        for (auto& p : outline)
            p = p / detail + origin;
    return outlines;
}

std::optional<QPointF> geometry_detail::closestOutlinePoint(const ShapeItem& shape, QPointF raw) {
    if (shape.kind == ShapeKind::Circle) {
        const auto center = shape.vertices[0];
        const auto direction = raw - center;
        const double distance = length(direction);
        if (distance > 1e-8)
            return center + direction / distance * length(shape.vertices[1] - center);
        return {};
    }
    const bool ellipse = shape.kind == ShapeKind::Ellipse;
    std::optional<QPointF> closest;
    double best = std::numeric_limits<double>::infinity();
    for (const auto& outline : shapeOutlines(shape)) {
        for (qsizetype i = 1; i < outline.size(); ++i) {
            const auto candidate = projectSegment(raw, outline[i - 1], outline[i]);
            const double d = length(candidate - raw);
            if (d < best) {
                best = d;
                closest = candidate;
            }
        }
    }
    if (ellipse && closest) {
        const auto oval = ovalBounds(shape);
        const auto delta = *closest - oval.center();
        const double scaled = std::hypot(2 * delta.x() / oval.width(), 2 * delta.y() / oval.height());
        if (scaled > 1e-8)
            closest = oval.center() + delta / scaled;
    }
    return closest;
}

namespace {

// Fuerza de rayas y puntos. Hasta 0,7 queda como siempre se guardó; de ahí a 1 sube hasta casi llena.
double shadeMarkStrength(double opacity) {
    const double o = std::clamp(opacity, 0.05, 1.0);
    return o <= 0.7 ? 0.28 * o : 0.196 + (o - 0.7) / 0.3 * 0.654;
}

} // namespace

double shadeToSlider(double opacity, ShadePattern pattern) {
    const double seen = pattern == ShadePattern::Solid ? (opacity - 0.06) / 0.94
                                                       : (shadeMarkStrength(opacity) - 0.05) / 0.80;
    return std::pow(std::clamp(seen, 0.0, 1.0), 1.0 / 1.6);
}

double sliderToShade(double position, ShadePattern pattern) {
    // El ojo distingue mucho mejor los tonos suaves: la primera mitad se queda con ellos.
    const double seen = std::pow(std::clamp(position, 0.0, 1.0), 1.6);
    if (pattern == ShadePattern::Solid)
        return 0.06 + 0.94 * seen;
    const double strength = 0.05 + 0.80 * seen;
    return strength <= 0.196 ? strength / 0.28 : 0.7 + (strength - 0.196) / 0.654 * 0.3;
}

namespace {

void drawShadedRegion(QPainter& painter, const ShapeItem& region) {
    const auto path = shapePath(region);
    const int layer = std::max(0, region.shadeLayer);
    QColor tone = region.color;
    const auto bounds = path.boundingRect();
    const double span = bounds.width() + bounds.height();
    const double spacing = std::isfinite(span) ? std::max(12.0, span / 160.0) : 12.0;

    const bool marked = region.shadePattern != ShadePattern::Solid && region.shadePattern != ShadePattern::Soft;
    const double strength = marked ? shadeMarkStrength(region.opacity) : 0.0;
    painter.save();
    if (!marked)
        painter.setOpacity(painter.opacity() * std::clamp(region.opacity, 0.05, 1.0));
    auto restoreGuard = qScopeGuard([&painter] { painter.restore(); });

    if (region.shadePattern == ShadePattern::Solid) {
        if (layer > 0)
            tone.setAlphaF(tone.alphaF() * 0.72);
        painter.fillPath(path, tone);
        if (layer > 0) {
            painter.save();
            painter.setClipPath(path, Qt::IntersectClip);
            QColor rim = region.color.lighter(128);
            rim.setAlphaF(rim.alphaF() * 0.45);
            painter.setPen(QPen(rim, 1.4));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
            painter.restore();
        }
        return;
    }

    if (region.shadePattern == ShadePattern::Soft) {
        // Lámina de cristal translúcido: degradado sutil de luz y mayor presencia en capas delanteras (profundidad 3D).
        const double hiAlpha = (layer == 0) ? 0.24 : (layer == 1 ? 0.32 : 0.36);
        const double loAlpha = (layer == 0) ? 0.16 : (layer == 1 ? 0.22 : 0.26);
        QColor hi = region.color.lighter(layer > 0 ? 118 : 110);
        QColor lo = region.color;
        hi.setAlphaF(hi.alphaF() * hiAlpha);
        lo.setAlphaF(lo.alphaF() * loAlpha);
        QLinearGradient grad(bounds.topLeft(), bounds.bottomRight());
        grad.setColorAt(0.0, hi);
        grad.setColorAt(1.0, lo);
        painter.fillPath(path, grad);
        if (layer > 0) {
            painter.save();
            painter.setClipPath(path, Qt::IntersectClip);
            QColor rim = region.color.lighter(130);
            rim.setAlphaF(rim.alphaF() * 0.42);
            painter.setPen(QPen(rim, 1.3));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
            painter.restore();
        }
        return;
    }

    // Patrones (Diagonal, Crosshatch, Grid, Dots): fondo suave + trama limpia con separación por capa.
    tone.setAlphaF(tone.alphaF() * strength * (layer == 0 ? .46 : .21));
    painter.fillPath(path, tone);

    if (!std::isfinite(span))
        return;
    QColor pattern = region.color;
    pattern.setAlphaF(pattern.alphaF() * std::min(1.0, strength * (layer > 0 ? 1.29 : 1.0)));
    painter.setClipPath(path, Qt::IntersectClip);
    QPainterPath marks;
    const double phase = (layer == 1) ? spacing * 0.5 : (layer == 2 ? spacing * 0.25 : 0.0);
    if (region.shadePattern == ShadePattern::Diagonal || region.shadePattern == ShadePattern::Crosshatch) {
        painter.setPen(QPen(pattern, .85));
        painter.setBrush(Qt::NoBrush);
        const bool flipDir = (region.shadePattern == ShadePattern::Diagonal && (layer % 2 == 1));
        for (int i = 0; i <= int(span / spacing) + 1; ++i) {
            if (!flipDir) {
                const QPointF start(bounds.left() + i * spacing + phase, bounds.bottom());
                marks.moveTo(start);
                marks.lineTo(start + QPointF(-bounds.height(), -bounds.height()));
            }
            if (flipDir || region.shadePattern == ShadePattern::Crosshatch) {
                const QPointF s2(bounds.left() + i * spacing + phase, bounds.top());
                marks.moveTo(s2);
                marks.lineTo(s2 + QPointF(-bounds.height(), bounds.height()));
            }
        }
    } else if (region.shadePattern == ShadePattern::Grid) {
        painter.setPen(QPen(pattern, .85));
        painter.setBrush(Qt::NoBrush);
        for (double x = bounds.left() + phase; x <= bounds.right(); x += spacing) {
            marks.moveTo(x, bounds.top());
            marks.lineTo(x, bounds.bottom());
        }
        for (double y = bounds.top() + phase; y <= bounds.bottom(); y += spacing) {
            marks.moveTo(bounds.left(), y);
            marks.lineTo(bounds.right(), y);
        }
    } else {
        painter.setPen(Qt::NoPen);
        painter.setBrush(pattern);
        const int columns = int(bounds.width() / spacing);
        const int rows = int(bounds.height() / spacing);
        for (int row = 0; row <= rows; ++row)
            for (int column = 0; column <= columns; ++column)
                marks.addEllipse(bounds.topLeft() + QPointF((column + (row % 2) * .5) * spacing + phase,
                                                          row * spacing + phase), 1.0, 1.0);
    }
    painter.drawPath(marks);
    if (layer > 0) {
        QColor rim = region.color.lighter(125);
        rim.setAlphaF(rim.alphaF() * std::min(1.0, strength * 1.25));
        painter.setPen(QPen(rim, 1.2));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(path);
    }
}
}
QRectF computeShapeBounds(const ShapeItem& shape) {
    auto bounds = shapePath(shape).boundingRect();
    const auto arrows = arrowPath(shape);
    if (!arrows.isEmpty())
        bounds = bounds.united(arrows.boundingRect());
    if (shape.kind == ShapeKind::Line && shape.linePattern == LinePattern::Dimension) {
        const double cap = std::clamp(shape.size * 3.2, 8.0, 22.0);
        bounds.adjust(-cap, -cap, cap, cap);
    }
    if (hasEditableMeasurementLabel(shape))
        bounds = bounds.united(measurement(shape).bounds);
    double padding = std::max(0.0, shape.size) / 2.0;
    if (highlightStyle(shape) == HighlightStyle::Glow)
        padding = std::max(padding, std::max(10.0, shape.size * 1.75) * 0.5 + 2.0);
    return bounds.adjusted(-padding, -padding, padding, padding);
}

QRectF shapeGeometryBounds(const ShapeItem& shape) {
    return shapePath(shape).boundingRect();
}

bool canFillShape(const ShapeItem& shape) {
    return shape.kind == ShapeKind::Circle || shape.kind == ShapeKind::Rectangle
        || shape.kind == ShapeKind::Ellipse || shape.kind == ShapeKind::Triangle
        || shape.kind == ShapeKind::Sector || (shape.kind == ShapeKind::Polyline && shape.closed);
}

bool supportsLineEnding(const ShapeItem& shape) {
    return (shape.kind == ShapeKind::Line && shape.linePattern != LinePattern::Dimension
            && !isEdgeMark(shape) && !isHighlightOverlay(shape) && !isPhysicsSpring(shape))
        || (shape.kind == ShapeKind::Polyline && !shape.closed) || shape.kind == ShapeKind::Curve;
}

bool containsShapeInterior(const ShapeItem& shape, QPointF point) {
    return (canFillShape(shape) || shape.kind == ShapeKind::ShadedRegion)
        && shape.shadeVisible && shape.bounds.contains(point) && shapePath(shape).contains(point);
}

namespace {
QRectF resizeFrame(QRectF bounds, double zoom) {
    const double margin = 14 / zoom;
    return bounds.adjusted(-margin, -margin, margin, margin);
}
QVector<QPointF> resizeHandles(QRectF frame) {
    return {{frame.left(), frame.center().y()}, {frame.right(), frame.center().y()},
            {frame.center().x(), frame.top()}, {frame.center().x(), frame.bottom()}};
}
bool hasResizeHandle(QRectF box, int index) {
    return (index < 2 ? box.width() : box.height()) > 1e-6;
}
}

QPointF shapeTurnHandle(const ShapeItem& shape, double zoom, const QRectF& sheet) {
    const QRectF frame = resizeFrame(shapeGeometryBounds(shape), zoom);
    const bool below = !sheet.isEmpty() && frame.top() - 31.0 / zoom < sheet.top();
    return {frame.center().x(), below ? frame.bottom() + 24.0 / zoom : frame.top() - 24.0 / zoom};
}

int hitTestResizeHandle(const ShapeItem& shape, QPointF point, double zoom) {
    if (isAutoVertexAngle(shape))
        return -1;
    const auto bounds = shapeGeometryBounds(shape);
    const auto handles = resizeHandles(resizeFrame(bounds, zoom));
    for (int i = 0; i < handles.size(); ++i)
        if (hasResizeHandle(bounds, i) && length(point - handles[i]) * zoom <= 8)
            return i;
    return -1;
}
QVector<QPointF> getShapeHandles(const ShapeItem& shape) {
    const auto& v=shape.vertices;
    if(shape.kind==ShapeKind::ShadedRegion)return {};
    if(shape.kind==ShapeKind::Polyline&&shape.closed&&v.size()>=64)return {}; // elipse girada: es un contorno, no vértices
    if(shape.kind==ShapeKind::Ellipse&&v.size()>=2) {
        // 4 handles cardinales (N, E, S, O) sobre la elipse para editar ancho (rx) y largo (ry)
        const QRectF r=QRectF(v[0],v[1]).normalized();
        const QPointF c=r.center();
        return {{c.x(),r.top()},{r.right(),c.y()},{c.x(),r.bottom()},{r.left(),c.y()}};
    }
    if(shape.kind==ShapeKind::Line&&shape.linePattern==LinePattern::Dimension&&v.size()>=2) {
        const QPointF a=v[0], b=v[1];
        const QPointF d=b-a;
        const double len=length(d);
        if(len>1e-3) {
            const QPointF u=d/len;
            const QPointF mid=(a+b)*0.5;
            const double gapHalf=dimensionGapHalf(shape,len,u,measurement(shape));
            return {a,b,mid-u*gapHalf,mid+u*gapHalf};
        }
    }
    if((shape.kind==ShapeKind::Rectangle||shape.kind==ShapeKind::Axes||shape.kind==ShapeKind::Solid3D)&&v.size()>=2){const QRectF r=QRectF(v[0],v[1]).normalized();return {r.topLeft(),r.topRight(),r.bottomRight(),r.bottomLeft()};}
    if(isAutoVertexAngle(shape)&&shape.attachments.size()>=3) // un solo tirador, en el arco que se ve
        if(const auto arc=arcGeometry(shape))return {arc->midpoint()};
    return v;
}
void applyHandleDrag(ShapeItem& shape,int index,const QPointF& point) {
    auto& v=shape.vertices;
    if(index<0)return;
    if(dragNamedFigureVertex(shape,index,point)) {
        shape.bounds=computeShapeBounds(shape);
        return;
    }
    if(shape.kind==ShapeKind::Line&&shape.linePattern==LinePattern::Dimension&&v.size()>=2) {
        if(index==0||index==1) {
            v[index]=point;
        } else if(index==2||index==3) {
            const QPointF a=v[0], b=v[1];
            const QPointF d=b-a;
            const double len=length(d);
            if(len>1e-3) {
                const QPointF u=d/len;
                const QPointF mid=(a+b)*0.5;
                const double proj=dot(point-mid,u);
                shape.dimensionGap=std::clamp(index==2 ? -proj : proj, 0.0, len*0.45);
            }
        }
    } else if(shape.kind==ShapeKind::Ellipse&&v.size()>=2) {
        // Editar semieje horizontal (ancho) o vertical (largo) manteniendo el centro fijo
        const QRectF r=QRectF(v[0],v[1]).normalized();
        const QPointF c=r.center();
        double rx=std::max(4.0,r.width()*0.5);
        double ry=std::max(4.0,r.height()*0.5);
        if(index==0||index==2)
            ry=std::max(4.0,std::abs(point.y()-c.y()));
        else if(index==1||index==3)
            rx=std::max(4.0,std::abs(point.x()-c.x()));
        v={QPointF(c.x()-rx,c.y()-ry),QPointF(c.x()+rx,c.y()+ry)};
    } else if((shape.kind==ShapeKind::Rectangle||shape.kind==ShapeKind::Axes||shape.kind==ShapeKind::Solid3D)&&v.size()>=2) {
        const auto handles=getShapeHandles(shape);if(index>=handles.size())return;
        const QRectF rect=QRectF(point,handles[(index+2)%4]).normalized();v={rect.topLeft(),rect.bottomRight()};
    } else if(index<v.size()) {
        if ((shape.kind == ShapeKind::Arc || shape.kind == ShapeKind::Sector) && v.size() >= 3) {
            if (index == 0) {
                const auto delta = point - v[0];
                for (auto& vertex : v)
                    vertex += delta;
            } else {
                const auto ray = point - v[0];
                if (length(ray) > 1e-8) {
                    if (index == 1) {
                        const auto direction = v[2] - v[0];
                        if (length(direction) > 1e-8)
                            v[2] = v[0] + direction / length(direction) * length(ray);
                        v[1] = point;
                    } else {
                        v[2] = v[0] + ray / length(ray) * length(v[1] - v[0]);
                    }
                }
            }
        } else if(shape.kind==ShapeKind::RightAngle&&v.size()>=3) {
            if(index==1){const auto delta=point-v[1];for(auto& vertex:v)vertex+=delta;}
            else {
                const auto other=v[index==0?2:0]-v[1];const double span=length(other);
                if(span>1e-8){const QPointF axis(-other.y()/span,other.x()/span);v[index]=v[1]+axis*dot(point-v[1],axis);}
                else v[index]=point;
            }
        } else if(shape.kind==ShapeKind::Circle&&index==0&&v.size()>=2){const auto delta=point-v[0];v[0]=point;v[1]+=delta;}
        else if(shape.kind==ShapeKind::Radical&&v.size()>=3) {
            if(index==0)v[0]=point;
            else if(index==1){v[1]=point;v[2].setY(point.y());v[2].setX(std::max(v[2].x(),point.x()+.5));}
            else if(index==2){v[2]=QPointF(std::max(v[1].x()+.5,point.x()),v[1].y());}
        } else v[index]=point;
    }
    shape.bounds=computeShapeBounds(shape);
}
void translateShape(ShapeItem& shape,const QPointF& delta) {for(auto& p:shape.vertices)p+=delta;shape.bounds=computeShapeBounds(shape);}
void scaleShape(ShapeItem& shape, QPointF anchor, double sx, double sy) {
    if (shape.kind == ShapeKind::Circle && shape.vertices.size() == 2 && std::abs(sx - sy) > 1e-8) {
        const auto oval = ovalBounds(shape);
        shape.vertices = {oval.topLeft(), oval.bottomRight()};
        shape.kind = ShapeKind::Ellipse;
    }
    for (auto& point : shape.vertices)
        point = anchor + QPointF((point.x() - anchor.x()) * sx, (point.y() - anchor.y()) * sy);
    shape.bounds = computeShapeBounds(shape);
}
bool hitTestShape(const ShapeItem& shape, const QPointF& point, double tolerance) {
    if (!shape.shadeVisible)
        return false;
    const double radius = std::max(0.0, tolerance);
    const QRectF bounds = !shape.bounds.isEmpty() ? shape.bounds : computeShapeBounds(shape);
    if (!bounds.adjusted(-radius, -radius, radius, radius).contains(point))
        return false;
    if (shape.kind == ShapeKind::ShadedRegion)
        return shapePath(shape).contains(point);
    if (isEdgeMark(shape))
        return bounds.adjusted(-radius, -radius, radius, radius).contains(point);
    QPainterPathStroker stroker;
    stroker.setWidth(std::max(0.01, shape.size + 2.0 * radius));
    stroker.setCapStyle(Qt::RoundCap);
    stroker.setJoinStyle(Qt::RoundJoin);
    if (hasEditableMeasurementLabel(shape) && measurement(shape).bounds.contains(point))
        return true;
    auto path=shapePath(shape);
    if(shape.kind==ShapeKind::Rectangle&&shape.vertices.size()>=2) {
        if(const auto spec=parseTableSpec(shape.label)) {
            const QRectF r=QRectF(shape.vertices[0],shape.vertices[1]).normalized();
            for(int i=1;i<spec->rows;++i) {
                const double y=r.top()+r.height()*i/double(spec->rows);
                path.moveTo(r.left(),y);path.lineTo(r.right(),y);
            }
            for(int j=1;j<spec->cols;++j) {
                const double x=r.left()+r.width()*j/double(spec->cols);
                path.moveTo(x,r.top());path.lineTo(x,r.bottom());
            }
        }
    }
    return stroker.createStroke(path).contains(point)||arrowPath(shape).contains(point);
}
double autoAngleDistance(const ShapeItem& shape, const QPointF& point) {
    const auto arc = isAutoVertexAngle(shape) ? arcGeometry(shape) : std::nullopt;
    if (!arc)
        return std::numeric_limits<double>::infinity();
    QPainterPath wedge(arc->center);
    wedge.arcTo(arc->circle(), arc->startDegrees, arc->sweepDegrees);
    wedge.closeSubpath();
    if (wedge.contains(point))
        return 0.0;
    double nearest = std::numeric_limits<double>::infinity();
    constexpr int kSteps = 24;
    for (int i = 0; i <= kSteps; ++i) {
        const double a = (arc->startDegrees + arc->sweepDegrees * i / kSteps) * std::numbers::pi / 180;
        nearest = std::min(nearest, length(point - arc->center - arc->radius * QPointF(std::cos(a), -std::sin(a))));
    }
    return nearest;
}
int hitTestHandle(const ShapeItem& shape,const QPointF& point,double radius) {
    const auto handles=getShapeHandles(shape);int result=-1;double best=std::max(0.0,radius);
    for(qsizetype i=0;i<handles.size();++i){const double d=length(point-handles[i]);if(d<=best){best=d;result=int(i);}}
    return result;
}
void drawShape(QPainter& painter,const ShapeItem& shape) {
    if(shape.vertices.isEmpty()||!shape.shadeVisible)return;
    painter.save();painter.setRenderHint(QPainter::Antialiasing);painter.setOpacity(painter.opacity()*std::clamp(shape.opacity,0.0,1.0));
    if(shape.kind==ShapeKind::ShadedRegion) {
        drawShadedRegion(painter,shape);
        painter.restore();
        return;
    }
    QPen pen(shape.color,std::max(.01,shape.size),Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin);
    if(shape.linePattern==LinePattern::Dashed)pen.setDashPattern({4.0,2.5});
    if(shape.linePattern==LinePattern::Dotted)pen.setDashPattern({.01,2.2});
    if (highlightStyle(shape) == HighlightStyle::Glow) {
        const QPainterPath p = shapePath(shape);
        QColor outer = shape.color;
        outer.setAlphaF(0.28);
        QColor mid = shape.color;
        mid.setAlphaF(0.55);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(outer, std::max(10.0, shape.size * 1.75), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(p);
        painter.setPen(QPen(mid, std::max(5.5, shape.size * 1.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(p);
        painter.setPen(QPen(shape.color.lighter(115), std::max(2.4, shape.size * 0.42), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(p);
        painter.restore();
        return;
    }
    if (isEdgeMark(shape) && shape.vertices.size() >= 2) {
        bool filled = false;
        const QPainterPath markPath = buildCongruenceMarkPath(shape, &filled);
        if (filled) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(shape.color);
            painter.drawPath(markPath);
            // Para punto divisor: pequeño núcleo contrastado limpio (estilo nodo GeoGebra, sin antenas)
            if (isDividerMark(shape)) {
                const QPointF mid = (shape.vertices[0] + shape.vertices[1]) * 0.5;
                const double rInner = std::clamp(shape.size * 0.45 + 0.9, 1.5, 2.4);
                const bool lightInk = (shape.color.lightness() > 140);
                painter.setBrush(lightInk ? QColor(18, 22, 28, 235) : QColor(248, 250, 252, 235));
                painter.drawEllipse(mid, rInner, rInner);
            }
        } else {
            QPen markPen(shape.color, std::max(1.2, shape.size * 0.95), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            painter.setPen(markPen);
            // Punto hueco: interior opaco para tapar la arista que pasa por debajo
            if (edgeMarkKind(shape) == EdgeMarkKind::Hollow)
                painter.setBrush(shape.color.lightness() > 140 ? QColor(18, 22, 28) : QColor(255, 255, 255));
            else
                painter.setBrush(Qt::NoBrush);
            painter.drawPath(markPath);
        }
        painter.restore();
        return;
    }
    if(shape.linePattern==LinePattern::Dimension&&shape.kind==ShapeKind::Line&&shape.vertices.size()>=2) {
        // Cota de medida |——   ——|: dos topes perpendiculares en extremos + hueco central para anotar medida (ej. "8 m")
        const QPointF a=shape.vertices[0], b=shape.vertices[1];
        const QPointF d=b-a;
        const double len=length(d);
        if(len>1e-3) {
            const QPointF u=d/len;
            const QPointF n(-u.y(),u.x());
            const double cap=std::clamp(shape.size*1.8,4.5,11.0);
            const auto label = measurement(shape);
            const QPointF mid=(a+b)*0.5;
            const double gapHalf = dimensionGapHalf(shape, len, u, label);
            QPainterPath dimPath;
            // Topes perpendiculares en ambos extremos
            dimPath.moveTo(a-n*cap); dimPath.lineTo(a+n*cap);
            dimPath.moveTo(b-n*cap); dimPath.lineTo(b+n*cap);
            if(len>gapHalf*2.05 && gapHalf > 0.5) {
                dimPath.moveTo(a); dimPath.lineTo(mid-u*gapHalf);
                dimPath.moveTo(mid+u*gapHalf); dimPath.lineTo(b);
            } else {
                dimPath.moveTo(a); dimPath.lineTo(b);
            }
            painter.setPen(pen);painter.setBrush(Qt::NoBrush);painter.drawPath(dimPath);
            drawMeasurement(painter, shape, label);
            painter.restore();
            return;
        }
    }
    if(shape.kind==ShapeKind::Solid3D&&shape.vertices.size()>=2) {
        const QRectF r=QRectF(shape.vertices[0],shape.vertices[1]).normalized();
        if(r.width()>1.0&&r.height()>1.0) {
            const auto g = buildSolid3D(shape);
            painter.setPen(pen);painter.setBrush(Qt::NoBrush);painter.drawPath(g.vis);
            QColor hidCol=shape.color; hidCol.setAlphaF(hidCol.alphaF()*0.58);
            QPen hidPen(hidCol,std::max(1.0,shape.size*0.85),Qt::CustomDashLine,Qt::RoundCap,Qt::RoundJoin);
            hidPen.setDashPattern({4.0,3.5});
            painter.setPen(hidPen);painter.drawPath(g.hid);
        }
        painter.restore();
        return;
    }
    if (shape.kind == ShapeKind::AngleMarker) {
        if (const auto arc = arcGeometry(shape)) {
            QPainterPath wedge;
            wedge.moveTo(arc->center);
            wedge.arcTo(arc->circle(), arc->startDegrees, arc->sweepDegrees);
            wedge.closeSubpath();
            QColor fillCol = shape.color;
            fillCol.setAlphaF(fillCol.alphaF() * 0.22);
            painter.fillPath(wedge, fillCol);
        }
    }
    if (shape.kind == ShapeKind::Rectangle && shape.fillColor.isValid() && shape.vertices.size() >= 2) {
        QColor fillCol = shape.fillColor;
        fillCol.setAlphaF(std::clamp(shape.fillOpacity, 0.05, 1.0) * shape.opacity);
        painter.fillPath(shapePath(shape), fillCol);
    }
    painter.setPen(pen);painter.setBrush(Qt::NoBrush);painter.drawPath(shapePath(shape));
    if ((shape.kind == ShapeKind::Circle || shape.kind == ShapeKind::Sector) && shape.vertices.size() >= 2) {
        QColor centerCol = shape.color;
        centerCol.setAlphaF(centerCol.alphaF() * 0.85);
        painter.setPen(Qt::NoPen);
        painter.setBrush(centerCol);
        const double cr = std::clamp(shape.size * 0.42, 1.1, 2.0);
        painter.drawEllipse(shape.vertices[0], cr, cr);
    }
    if(shape.kind==ShapeKind::Rectangle&&shape.vertices.size()>=2) {
        if(const auto spec=parseTableSpec(shape.label)) {
            const QRectF r=QRectF(shape.vertices[0],shape.vertices[1]).normalized();
            QPainterPath gridPath;
            for(int i=1;i<spec->rows;++i) {
                const double y=r.top()+r.height()*i/double(spec->rows);
                gridPath.moveTo(r.left(),y);gridPath.lineTo(r.right(),y);
            }
            for(int j=1;j<spec->cols;++j) {
                const double x=r.left()+r.width()*j/double(spec->cols);
                gridPath.moveTo(x,r.top());gridPath.lineTo(x,r.bottom());
            }
            painter.setPen(pen);
            painter.drawPath(gridPath);
        }
    }
    if(shape.kind==ShapeKind::Axes&&shape.vertices.size()>=2&&!shape.label.trimmed().isEmpty()) {
        const QString formula=cleanMathFormula(shape.label);
        if(isValidMathFunction(formula)) {
            const QRectF r=QRectF(shape.vertices[0],shape.vertices[1]).normalized();
            const QString cacheKey = QStringLiteral("%1|%2,%3,%4,%5")
                                         .arg(formula)
                                         .arg(qRound(r.left() * 10.0))
                                         .arg(qRound(r.top() * 10.0))
                                         .arg(qRound(r.width() * 10.0))
                                         .arg(qRound(r.height() * 10.0));
            static std::mutex s_axesCacheMutex;
            static QHash<QString, QPainterPath> s_axesCurveCache;
            QPainterPath curvePath;
            bool cacheHit = false;
            {
                std::lock_guard<std::mutex> lock(s_axesCacheMutex);
                if (auto it = s_axesCurveCache.constFind(cacheKey); it != s_axesCurveCache.constEnd()) {
                    curvePath = *it;
                    cacheHit = true;
                }
            }
            if (!cacheHit) {
                const QRectF clipBounds=r.adjusted(0,-4,0,4);
                const double originX=r.center().x(), originY=r.center().y();
                constexpr double unit=40.0;
                constexpr double step=2.0;
                bool inSubpath=false;
                double prevWorldY=0.0;
                const double maxJump=std::max(160.0,r.height()*1.25);
                for(double worldX=r.left();;worldX=std::min(worldX+step,r.right())) {
                    const double xMath=(worldX-originX)/unit;
                    double yMath=0.0;
                    if(evaluateMathFunction(formula,xMath,yMath)&&std::isfinite(yMath)) {
                        const double worldY=originY-yMath*unit;
                        if(worldY>=clipBounds.top()&&worldY<=clipBounds.bottom()) {
                            if(!inSubpath||std::abs(worldY-prevWorldY)>maxJump) {
                                curvePath.moveTo(worldX,worldY);
                            } else {
                                curvePath.lineTo(worldX,worldY);
                            }
                            inSubpath=true;
                            prevWorldY=worldY;
                        } else {
                            inSubpath=false;
                        }
                    } else {
                        inSubpath=false;
                    }
                    if(worldX>=r.right()-1e-6)break;
                }
                std::lock_guard<std::mutex> lock(s_axesCacheMutex);
                if (s_axesCurveCache.size() >= 64)
                    s_axesCurveCache.clear();
                s_axesCurveCache.insert(cacheKey, curvePath);
            }
            QColor curveColor=shape.color.lighter(112);
            QPen curvePen(curveColor,std::max(1.6,shape.size*1.15),Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin);
            painter.setPen(curvePen);
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(curvePath);

            const QString displayLabel=shape.label.contains(QLatin1Char('='))
                ? shape.label.trimmed()
                : (QStringLiteral("f(x) = ") + formula);
            QFont fnFont=measurementFont(shape);
            fnFont.setPixelSize(std::clamp(qRound(11+shape.size),12,20));
            fnFont.setItalic(true);
            painter.setFont(fnFont);
            painter.setPen(curveColor);
            const QFontMetricsF fm(fnFont);
            const QRectF textRect(r.left()+6,r.top()+4,std::max(10.0,r.width()-12),fm.height()+4);
            painter.drawText(textRect,Qt::AlignRight|Qt::AlignTop,displayLabel);
        }
    }
    // Cuadradito automático de ángulo recto (90°) en triángulos rectángulos
    if(shape.kind==ShapeKind::Triangle&&shape.vertices.size()>=3) {
        for(int i=0;i<3;++i) {
            const QPointF c=shape.vertices[i];
            const QPointF u=shape.vertices[(i+1)%3]-c;
            const QPointF v=shape.vertices[(i+2)%3]-c;
            const double lu=length(u), lv=length(v);
            if(lu>8.0&&lv>8.0&&std::abs(dot(u,v)/(lu*lv))<=0.016) {
                const double maxInside=(lu*lv)/(lu+lv)*0.55;
                const double sq=std::min({std::max(3.0,std::min(lu,lv)*0.14),22.0,maxInside});
                const QPointF eu=u/lu*sq, ev=v/lv*sq;
                QPen sqPen(shape.color,std::max(1.1,shape.size*0.65),Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin);
                painter.setPen(sqPen);
                QPainterPath mark;
                mark.moveTo(c+eu);
                mark.lineTo(c+eu+ev);
                mark.lineTo(c+ev);
                painter.drawPath(mark);
                break;
            }
        }
    }
    if (shape.kind == ShapeKind::AngleMarker && !isAutoVertexAngle(shape))
        drawMeasurement(painter, shape, measurement(shape));
    painter.setPen(Qt::NoPen);painter.setBrush(shape.color);painter.drawPath(arrowPath(shape));painter.restore();
}
namespace {
QList<QPolygonF> tracedLines(const ShapeItem& shape) {
    if (shape.vertices.isEmpty() || shape.kind == ShapeKind::ShadedRegion)
        return {};
    if (isEdgeMark(shape) && shape.vertices.size() >= 2) {
        bool filled = false;
        const QPainterPath mark = buildCongruenceMarkPath(shape, &filled);
        return filled ? QList<QPolygonF>{} : mark.toSubpathPolygons();
    }
    if (shape.kind == ShapeKind::Solid3D && shape.vertices.size() >= 2) {
        const auto solid = buildSolid3D(shape);
        return solid.vis.toSubpathPolygons() + solid.hid.toSubpathPolygons();
    }
    return shapePath(shape).toSubpathPolygons();
}
} // namespace

double shapeInkLength(const ShapeItem& shape) {
    double total = 0.0;
    for (const auto& line : tracedLines(shape))
        for (qsizetype i = 1; i < line.size(); ++i)
            total += length(line[i] - line[i - 1]);
    return total;
}

// Se pinta la figura de verdad dejando ver solo por donde ya pasó el lápiz: así guiones y grosores salen como quedarán.
void drawShapeTraced(QPainter& painter, const ShapeItem& shape, double inkLength, double rest) {
    if (rest >= 1.0) {
        drawShape(painter, shape);
        return;
    }
    QPainterPath passed, seen;
    for (const auto& line : tracedLines(shape)) {
        if (line.isEmpty() || inkLength <= 0.0)
            break;
        passed.moveTo(line.first());
        for (qsizetype i = 1; i < line.size() && inkLength > 0.0; ++i) {
            const QPointF step = line[i] - line[i - 1];
            const double size = length(step);
            passed.lineTo(size <= inkLength ? line[i] : line[i - 1] + step * (inkLength / size));
            inkLength -= size;
        }
    }
    if (!passed.isEmpty()) {
        QPainterPathStroker pen;
        pen.setWidth(highlightStyle(shape) == HighlightStyle::Glow ? std::max(10.0, shape.size * 1.75) + 2.0 : shape.size + 2.0);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        seen = pen.createStroke(passed);
        seen.setFillRule(Qt::WindingFill);
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setClipPath(seen, Qt::IntersectClip);
        drawShape(painter, shape);
        painter.restore();
    }
    if (rest <= 0.0)
        return;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    if (!seen.isEmpty()) { // solo lo que falta: pintado dos veces, el trazo engordaría hasta terminar
        QPainterPath missing;
        missing.addRect(computeShapeBounds(shape).adjusted(-60.0, -60.0, 60.0, 60.0));
        painter.setClipPath(missing.subtracted(seen), Qt::IntersectClip);
    }
    if (shape.kind == ShapeKind::Axes) {
        const QRectF all = computeShapeBounds(shape).adjusted(-40.0, -40.0, 40.0, 40.0);
        painter.setClipRect(QRectF(all.topLeft(), QSizeF(all.width() * rest, all.height())), Qt::IntersectClip);
    } else {
        painter.setOpacity(painter.opacity() * rest);
    }
    drawShape(painter, shape);
    painter.restore();
}

void drawImageItem(QPainter& painter, const ImageItem& image, const QImage& pixels) {
    painter.save();
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    painter.setOpacity(painter.opacity() * image.opacity);
    if (image.flippedH || std::abs(image.rotationDeg) > 1e-3) {
        const QPointF c = image.rect.center();
        painter.translate(c);
        painter.rotate(image.rotationDeg);
        if (image.flippedH)
            painter.scale(-1.0, 1.0);
        painter.translate(-c);
    }
    if (image.rounded) {
        const double r = std::min(image.rect.width(), image.rect.height()) * 0.08;
        QPainterPath shape;
        shape.addRoundedRect(image.rect, r, r);
        painter.setClipPath(shape, Qt::IntersectClip);
    }
    painter.drawImage(image.rect, pixels);
    painter.restore();
}

void drawSelectionFrame(QPainter& painter, const QPolygonF& outline, double zoom) {
    QColor line = kMarkBlue;
    line.setAlpha(191);
    QPen pen(line, 1.2 / zoom);
    pen.setDashPattern({5.0 / 1.2, 4.0 / 1.2});
    pen.setCapStyle(Qt::FlatCap);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawPolygon(outline);
}

void drawSelectionHandle(QPainter& painter, const QPointF& center, double zoom, SelectionHandle kind) {
    // Cambiar tamaño: aro. Mover un vértice: punto con filo blanco. Girar: punto grande.
    const double outer = kind == SelectionHandle::Vertex ? 6.0 : 6.75;
    const double inner = kind == SelectionHandle::Resize ? 5.0 : 4.5;
    painter.setPen(Qt::NoPen);
    painter.setBrush(kind == SelectionHandle::Vertex ? QColor(Qt::white) : kMarkBlue);
    painter.drawEllipse(center, outer / zoom, outer / zoom);
    if (kind == SelectionHandle::Turn)
        return;
    painter.setBrush(kind == SelectionHandle::Vertex ? kMarkBlue : QColor(Qt::white));
    painter.drawEllipse(center, inner / zoom, inner / zoom);
}

void drawSelectionOverlay(QPainter& painter, const ShapeItem& shape, double zoom, bool showResizeHandles, const QRectF& sheet) {
    zoom = std::max(.01, zoom);
    showResizeHandles = showResizeHandles && !isAutoVertexAngle(shape); // le basta el punto del arco
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    const auto bounds = showResizeHandles ? shapeGeometryBounds(shape) : computeShapeBounds(shape);
    const auto frame = showResizeHandles ? resizeFrame(bounds, zoom) : bounds.adjusted(-3 / zoom, -3 / zoom, 3 / zoom, 3 / zoom);
    drawSelectionFrame(painter, frame, zoom);
    if (showResizeHandles) {
        const auto handles = resizeHandles(frame);
        for (int i = 0; i < handles.size(); ++i)
            if (hasResizeHandle(bounds, i))
                drawSelectionHandle(painter, handles[i], zoom);
        if (canTurnShape(shape))
            drawSelectionHandle(painter, shapeTurnHandle(shape, zoom, sheet), zoom, SelectionHandle::Turn);
    }
    for (const auto& point : getShapeHandles(shape))
        drawSelectionHandle(painter, point, zoom, SelectionHandle::Vertex);
    painter.restore();
}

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

bool isValidMathFunction(const QString& expr) {
    const QString cleaned = cleanMathFormula(expr);
    if (cleaned.isEmpty())
        return false;
    double y = 0.0;
    return evaluateMathFunction(cleaned, 1.0, y);
}

} // namespace finily
