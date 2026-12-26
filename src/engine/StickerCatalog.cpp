#include "engine/StickerCatalog.h"

#include "core/ShapeProtocols.h"
#include "core/Utils.h"

#include <QFontMetricsF>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace finily {
namespace {

// Colores centinela para plantillas integradas (adaptables al tema al instanciar)
const QColor kInkMain(QStringLiteral("#f8fafc"));
const QColor kAccent1(QStringLiteral("#38bdf8"));
const QColor kAccent2(QStringLiteral("#facc15"));
const QColor kAccent3(QStringLiteral("#4ade80"));

QPointF unitVec(const QPointF& v) {
    const double len = std::hypot(v.x(), v.y());
    return (len > 1e-9) ? (v / len) : QPointF(1.0, 0.0);
}

QPointF lerpPt(const QPointF& a, const QPointF& b, double t) {
    return a + (b - a) * t;
}

ShapeItem makeLine(const QPointF& a,
                          const QPointF& b,
                          const QColor& color = kInkMain,
                          double size = 2.2,
                          LinePattern pattern = LinePattern::Solid,
                          const QString& label = QString(),
                          LineEnding ending = LineEnding::None) {
    ShapeItem s;
    s.kind = ShapeKind::Line;
    s.color = color;
    s.size = size;
    s.linePattern = pattern;
    s.lineEnding = ending;
    s.label = label;
    s.vertices = {a, b};
    return s;
}

ShapeItem makeTriangle(const QPointF& a,
                              const QPointF& b,
                              const QPointF& c,
                              const QColor& color = kInkMain,
                              double size = 2.2) {
    // Polilínea cerrada de 3 vértices: evita el cuadradito blanco automático de
    // ShapeKind::Triangle (que se duplicaba sobre nuestro RightAngle de color acento).
    ShapeItem s;
    s.kind = ShapeKind::Polyline;
    s.color = color;
    s.size = size;
    s.closed = true;
    s.vertices = {a, b, c};
    return s;
}

ShapeItem makePolyline(const QVector<QPointF>& pts,
                              bool closed = true,
                              const QColor& color = kInkMain,
                              double size = 2.2,
                              LinePattern pattern = LinePattern::Solid) {
    ShapeItem s;
    s.kind = ShapeKind::Polyline;
    s.color = color;
    s.size = size;
    s.closed = closed;
    s.linePattern = pattern;
    s.vertices = pts;
    return s;
}

ShapeItem makeCircle(const QPointF& center,
                            double radius,
                            const QColor& color = kInkMain,
                            double size = 2.2,
                            LinePattern pattern = LinePattern::Solid) {
    ShapeItem s;
    s.kind = ShapeKind::Circle;
    s.color = color;
    s.size = size;
    s.linePattern = pattern;
    s.closed = true;
    s.vertices = {center, center + QPointF(radius, 0.0)};
    return s;
}

// AngleMarker con radio visual exacto `visualRadius` (arcGeometry usa 0.32 * min(|v1-V|, |v2-V|))
ShapeItem makeAngle(const QPointF& vertex,
                           const QPointF& ray1Target,
                           const QPointF& ray2Target,
                           const QColor& color = kAccent1,
                           double visualRadius = 18.0,
                           double size = 1.55) {
    const double armLen = visualRadius / 0.32;
    ShapeItem s;
    s.kind = ShapeKind::AngleMarker;
    s.color = color;
    s.size = size;
    s.label = autoVertexAngleLabel();
    s.vertices = {
        vertex,
        vertex + unitVec(ray1Target - vertex) * armLen,
        vertex + unitVec(ray2Target - vertex) * armLen,
    };
    return s;
}

TextItem makeLabel(const QPointF& centerPt,
                          const QString& text,
                          const QColor& color = kInkMain,
                          double fontSize = 14.0) {
    TextItem t;
    t.text = text;
    t.color = color;
    t.fontSize = fontSize;
    const QFontMetricsF m(textFont(fontSize));
    t.pos = QPointF(centerPt.x() - m.horizontalAdvance(text) * 0.5,
                    centerPt.y() - m.height() * 0.5);
    t.bounds = textBounds(t);
    return t;
}

StickerTemplate& addTemplate(QVector<StickerTemplate>& list,
                                    const QString& id,
                                    const QString& title,
                                    const QString& category,
                                    const QString& formula,
                                    const QStringList& keywords) {
    StickerTemplate tpl;
    tpl.id = id;
    tpl.title = title;
    tpl.category = category;
    tpl.formula = formula;
    tpl.keywords = keywords;
    tpl.baseSize = QSizeF(220.0, 135.0);
    list.append(std::move(tpl));
    return list.last();
}

} // namespace

void appendPhysicsStickers(QVector<StickerTemplate>& list) {
    // Plano Inclinado
    {
        auto& t = addTemplate(
            list, QStringLiteral("phys_inclined_plane"), QStringLiteral("Plano Inclinado"),
            QStringLiteral("Física"), QStringLiteral("F = m·g·sen θ"),
            {QStringLiteral("fisica"), QStringLiteral("plano"), QStringLiteral("inclinado"),
             QStringLiteral("dinamica"), QStringLiteral("fuerza")});
        const QPointF A(-86, 46);
        const QPointF B(86, 46);
        const QPointF C(86, -42);
        const QPointF slopeDir = unitVec(C - A);
        const QPointF slopeNorm(-slopeDir.y(), slopeDir.x());
        const QPointF upNorm = -slopeNorm;
        const QPointF blkCenter = lerpPt(A, C, 0.48) + upNorm * 16.0;
        const QPointF halfU = slopeDir * 18.0;
        const QPointF halfV = upNorm * 13.0;
        t.shapes = {
            makeTriangle(A, B, C),
            makeLine(QPointF(-96, 46), QPointF(96, 46), kInkMain, 2.0),
            makeLine(QPointF(-96, 46), QPointF(96, 46), kAccent2, 1.5, LinePattern::Solid,
                     edgeMarkLabel(EdgeMarkKind::Wall)),
            makePolyline({blkCenter - halfU - halfV, blkCenter + halfU - halfV,
                          blkCenter + halfU + halfV, blkCenter - halfU + halfV},
                         true, kAccent1, 2.2),
            makeAngle(A, B, C, kAccent2, 24.0),
            makeLine(blkCenter, blkCenter + QPointF(0.0, 42.0), kAccent2, 2.0, LinePattern::Solid,
                     QString(), LineEnding::Arrow),
            makeLine(blkCenter, blkCenter + upNorm * 34.0, kAccent3, 2.0, LinePattern::Solid,
                     QString(), LineEnding::Arrow),
        };
        t.texts = {
            makeLabel(blkCenter, QStringLiteral("m"), kAccent1, 13.0),
            makeLabel(QPointF(-38, 34), QStringLiteral("θ"), kAccent2, 13.0),
            makeLabel(blkCenter + QPointF(14, 34), QStringLiteral("mg"), kAccent2, 12.0),
            makeLabel(blkCenter + upNorm * 38.0 + QPointF(-12, 0), QStringLiteral("N"), kAccent3, 12.0),
        };
    }

    // Polea Fija
    {
        auto& t = addTemplate(
            list, QStringLiteral("phys_pulley"), QStringLiteral("Polea Fija"),
            QStringLiteral("Física"), QStringLiteral("T₁ = T₂"),
            {QStringLiteral("fisica"), QStringLiteral("polea"), QStringLiteral("tension"),
             QStringLiteral("atwood"), QStringLiteral("masas")});
        const QPointF ceilL(-60, -52);
        const QPointF ceilR(60, -52);
        const QPointF center(0, -24);
        const double r = 18.0;
        t.shapes = {
            makeLine(ceilL, ceilR, kInkMain, 2.2),
            makeLine(ceilL, ceilR, kAccent2, 1.5, LinePattern::Solid,
                     edgeMarkLabel(EdgeMarkKind::WallFlip)),
            makeLine(QPointF(0, -52), center, kInkMain, 2.2),
            makeCircle(center, r, kAccent1, 2.2),
            makeCircle(center, 2.8, kInkMain, 2.0),
            makeLine(QPointF(-r, -24), QPointF(-r, 18), kInkMain, 1.9),
            makeLine(QPointF(r, -24), QPointF(r, 26), kInkMain, 1.9),
            makePolyline({QPointF(-r - 14, 18), QPointF(-r + 14, 18),
                          QPointF(-r + 14, 42), QPointF(-r - 14, 42)},
                         true, kAccent3, 2.1),
            makePolyline({QPointF(r - 15, 26), QPointF(r + 15, 26),
                          QPointF(r + 15, 52), QPointF(r - 15, 52)},
                         true, kAccent2, 2.1),
        };
        t.texts = {
            makeLabel(QPointF(-r, 30), QStringLiteral("m₁"), kAccent3, 12.5),
            makeLabel(QPointF(r, 39), QStringLiteral("m₂"), kAccent2, 12.5),
            makeLabel(QPointF(-32, -4), QStringLiteral("T"), kAccent1, 12.0),
        };
    }

    // Sistema Masa–Resorte
    {
        auto& t = addTemplate(
            list, QStringLiteral("phys_spring_block"), QStringLiteral("Masa–Resorte"),
            QStringLiteral("Física"), QStringLiteral("F = -k·x"),
            {QStringLiteral("fisica"), QStringLiteral("resorte"), QStringLiteral("hooke"),
             QStringLiteral("masa"), QStringLiteral("elastico")});
        t.shapes = {
            makeLine(QPointF(-86, -40), QPointF(-86, 40), kInkMain, 2.2),
            makeLine(QPointF(-86, -40), QPointF(-86, 40), kAccent2, 1.5, LinePattern::Solid,
                     edgeMarkLabel(EdgeMarkKind::WallFlip)),
            makeLine(QPointF(-86, 40), QPointF(92, 40), kInkMain, 2.2),
            makeLine(QPointF(-86, 40), QPointF(92, 40), kAccent2, 1.5, LinePattern::Solid,
                     edgeMarkLabel(EdgeMarkKind::Wall)),
            makeLine(QPointF(-86, 16), QPointF(18, 16), kAccent1, 2.2, LinePattern::Solid,
                     physicsSpringLabel()),
            makePolyline({QPointF(18, -6), QPointF(68, -6), QPointF(68, 40), QPointF(18, 40)},
                         true, kAccent3, 2.2),
        };
        t.texts = {
            makeLabel(QPointF(-34, -8), QStringLiteral("k"), kAccent1, 14.0),
            makeLabel(QPointF(43, 17), QStringLiteral("m"), kAccent3, 15.0),
        };
    }

    // Péndulo Simple
    {
        auto& t = addTemplate(
            list, QStringLiteral("phys_pendulum"), QStringLiteral("Péndulo Simple"),
            QStringLiteral("Física"), QStringLiteral("T = 2π√(L/g)"),
            {QStringLiteral("fisica"), QStringLiteral("pendulo"), QStringLiteral("oscilacion"),
             QStringLiteral("gravedad")});
        const QPointF pivot(0, -48);
        const QPointF bob(44, 34);
        t.shapes = {
            makeLine(QPointF(-64, -48), QPointF(64, -48), kInkMain, 2.2),
            makeLine(QPointF(-64, -48), QPointF(64, -48), kAccent2, 1.5, LinePattern::Solid,
                     edgeMarkLabel(EdgeMarkKind::WallFlip)),
            makeLine(pivot, QPointF(0, 44), kInkMain, 1.5, LinePattern::Dashed),
            makeLine(pivot, bob, kAccent1, 2.1),
            makeAngle(pivot, QPointF(0, 44), bob, kAccent2, 26.0),
            makeCircle(bob, 13.0, kAccent3, 2.2),
        };
        t.texts = {
            makeLabel(QPointF(13, -14), QStringLiteral("θ"), kAccent2, 13.0),
            makeLabel(QPointF(34, -4), QStringLiteral("L"), kAccent1, 13.5),
            makeLabel(bob, QStringLiteral("m"), kAccent3, 13.0),
        };
    }

    // Circuito Eléctrico Básico
    {
        auto& t = addTemplate(
            list, QStringLiteral("phys_circuit"), QStringLiteral("Circuito Básico"),
            QStringLiteral("Física"), QStringLiteral("V = I·R"),
            {QStringLiteral("fisica"), QStringLiteral("circuito"), QStringLiteral("ohm"),
             QStringLiteral("resistencia"), QStringLiteral("bateria")});
        t.shapes = {
            // Alambres superior, laterales e inferior (pila izquierda, resistencia arriba)
            makeLine(QPointF(-70, -34), QPointF(-28, -34), kInkMain, 2.0),
            makeLine(QPointF(-28, -34), QPointF(28, -34), kAccent1, 2.0, LinePattern::Solid,
                     physicsSpringLabel()),
            makeLine(QPointF(28, -34), QPointF(70, -34), kInkMain, 2.0),
            makeLine(QPointF(70, -34), QPointF(70, 34), kInkMain, 2.0),
            makeLine(QPointF(70, 34), QPointF(-70, 34), kInkMain, 2.0),
            makeLine(QPointF(-70, 34), QPointF(-70, 7), kInkMain, 2.0),
            makeLine(QPointF(-70, -7), QPointF(-70, -34), kInkMain, 2.0),
            // Símbolo de batería (+ largo / - corto)
            makeLine(QPointF(-84, -7), QPointF(-56, -7), kAccent2, 2.4),
            makeLine(QPointF(-78, 7), QPointF(-62, 7), kAccent2, 2.4),
            // Flecha de corriente
            makeLine(QPointF(38, -22), QPointF(60, -22), kAccent3, 1.8, LinePattern::Solid,
                     QString(), LineEnding::Arrow),
        };
        t.texts = {
            makeLabel(QPointF(0, -50), QStringLiteral("R"), kAccent1, 13.5),
            makeLabel(QPointF(-96, 0), QStringLiteral("V"), kAccent2, 13.5),
            makeLabel(QPointF(50, -10), QStringLiteral("I"), kAccent3, 12.5),
        };
    }

    // Lente Convergente (Óptica)
    {
        auto& t = addTemplate(
            list, QStringLiteral("phys_lens"), QStringLiteral("Lente Convergente"),
            QStringLiteral("Física"), QStringLiteral("1/f = 1/p + 1/q"),
            {QStringLiteral("fisica"), QStringLiteral("optica"), QStringLiteral("lente"),
             QStringLiteral("foco")});
        t.shapes = {
            makeLine(QPointF(-96, 0), QPointF(96, 0), kInkMain, 1.5, LinePattern::Dashed),
            makeLine(QPointF(0, -48), QPointF(0, 48), kAccent1, 2.4, LinePattern::Solid,
                     QString(), LineEnding::DoubleArrow),
            makeLine(QPointF(-46, -4), QPointF(-46, 4), kAccent2, 2.0),
            makeLine(QPointF(46, -4), QPointF(46, 4), kAccent2, 2.0),
            makeLine(QPointF(-74, 0), QPointF(-74, -26), kAccent3, 2.2, LinePattern::Solid,
                     QString(), LineEnding::Arrow),
            makeLine(QPointF(-74, -26), QPointF(0, -26), kAccent3, 1.5),
            makeLine(QPointF(0, -26), QPointF(78, 22), kAccent3, 1.5),
        };
        t.texts = {
            makeLabel(QPointF(-46, 14), QStringLiteral("F"), kAccent2, 13.0),
            makeLabel(QPointF(46, 14), QStringLiteral("F'"), kAccent2, 13.0),
        };
    }
}

} // namespace finily
