#include "WelcomeDrawing.h"

#include <QFontMetricsF>
#include <QPainterPath>
#include <array>

namespace finily::welcome {
namespace {

Points loops(int count, double width, double height) {
    Points points;
    for (int i = 0; i <= count * 26; ++i) {
        const double angle = i / 26.0 * 2 * pi;
        points.append({width * i / (count * 26) - width/2 + std::sin(angle)*height*.62,
                       -std::cos(angle)*height*.5*(1 + .12*std::sin(angle*.31))});
    }
    return points;
}

void pencils(QPainter& p, double t) {
    static const Points lines[] = {loops(6, 470, 78), loops(8, 470, 58)};
    for (int i = 0; i < 2; ++i) {
        const double k = (t - .15 - i*.25) / 1.9;
        const Trace end = trace(lines[i], smooth(k)*.25 + unit(k)*.75);
        p.save();
        p.translate(i ? 0 : -215, i ? 25 : -95);
        if (k > 0)
            ink(p, lines[i], i ? 4.5 : 9, QColor(i ? "#D9364A" : "#1D1D1F"),
                end, i ? .12 : 1);
        pen(p, i ? "boli" : "pluma", end.tip, 300, ramp(t, i*.2, .35 + i*.2));
        p.restore();
    }
    const double k = ramp(t, .75, 2.2);
    if (k <= 0)
        return;
    static const Points highlight = curve({{-235,6},{-110,-6},{20,5},{130,-4},{235,3}}, 30);
    const Trace end = trace(highlight, k);
    QPainterPath path(highlight.first());
    for (qsizetype i = 1; i <= end.index; ++i)
        path.lineTo(highlight[i]);
    path.lineTo(end.tip);
    p.save();
    p.translate(215, 140);
    p.strokePath(path, QPen(QColor(250, 204, 21, 153), 36, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
    pen(p, "resal", end.tip + QPointF(0, 6), 300, ramp(t, .7, .95));
    p.restore();
}

Points polygon(const Points& vertices, int samples) {
    Points points;
    for (qsizetype i = 0; i < vertices.size(); ++i)
        for (int j = 0; j < samples; ++j)
            points.append(mix(vertices[i], vertices[(i + 1) % vertices.size()], double(j)/samples));
    points.append(vertices.first());
    return points;
}

std::array<Points, 3> cleanFigures() {
    Points circle, star;
    for (int i = 0; i <= 120; ++i) {
        const double angle = -pi/2 + i/120.0*2*pi;
        circle.append(QPointF(std::cos(angle), std::sin(angle)) * 92);
    }
    for (int i = 0; i < 10; ++i) {
        const double angle = -pi/2 + i*pi/5;
        star.append(QPointF(std::cos(angle), std::sin(angle)) * (i % 2 ? 42 : 100));
    }
    return {circle, polygon({{0,-98},{104,82},{-104,82}}, 44), polygon(star, 14)};
}

void figures(QPainter& p, double t) {
    static const auto clean = cleanFigures();
    static const auto rough = [] {
        auto result = clean;
        for (int i = 0; i < 3; ++i) {
            Points& points = result[i];
            for (qsizetype j = 0; j < points.size(); ++j) {
                const double k = double(j) / (points.size() - 1);
                const auto pt = points[j];
                points[j] = {pt.x()*(1 + .05*std::sin(k*9 + i)) + 6*std::sin(k*17 + i*2) + k*8,
                             pt.y()*(1 + .06*std::cos(k*8 + i)) + 6*std::cos(k*13 + i) - k*5};
            }
        }
        return result;
    }();
    const QColor colors[] = {QColor("#3347D6"), QColor("#D9364A"), QColor("#16A34A")};
    for (int i = 0; i < 3; ++i) {
        const double u = t - .1 - i*.55;
        if (u <= 0)
            continue;
        const double q = smoothTwice((u - 1.25) / .35);
        Points points = rough[i];
        for (qsizetype j = 0; j < points.size(); ++j)
            points[j] = mix(points[j], clean[i][j], q);
        p.save();
        p.translate((i - 1)*290, -20);
        const double z = 1 + .07*std::sin(pi*unit((u - 1.3)/.5));
        p.scale(z, z);
        if (q > 0) {
            const double opacity = p.opacity();
            p.setOpacity(opacity * q * .14);
            p.setPen(Qt::NoPen);
            p.setBrush(colors[i]);
            p.drawPolygon(QPolygonF(points), Qt::WindingFill);
            p.setOpacity(opacity);
        }
        const Trace end = trace(points, u);
        ink(p, points, 7, colors[i], end, .1);
        if (q < 1)
            pen(p, "azul", end.tip, 230, (1 - q)*ramp(u, 0, .2));
        p.restore();
    }
}

void notebooks(QPainter& p, double t) {
    const char* covers[] = {"cuad0", "cuad2", "cuad3", "cuad4", "cuad1"};
    for (int i = 2; i >= -2; --i) {
        const double k = smoothTwice((t - .05 - std::abs(i)*.09) / .9);
        p.save();
        p.setOpacity(p.opacity() * ramp(t, 0, .3));
        p.translate(i*205*k, -28 + i*i*13*k + (1 - k)*60);
        p.rotate(i*.085*k*180/pi);
        p.drawImage(QRectF(-154,-168,308,336), image(covers[i + 2]));
        p.restore();
    }
}

void stamps(QPainter& p, double t) {
    const double k = smoothTwice(t / .8), panelX = 265 + (1 - k)*90;
    p.save();
    p.setOpacity(p.opacity() * k);
    p.drawImage(QRectF(panelX - 160, -285, 372*.92, 601*.92), image("elem2"));
    p.restore();
    struct Stamp { const char* text; const char* color; QPointF start, end; double rotation; };
    const Stamp stamps[] = {
        {"Ejercicio", "#C2452D", {-95,-140}, {-330,-130}, -.05},
        {"Solución", "#1F7A4D", {25,-110}, {-130,-20}, .04},
        {"Teorema", "#6B3FA0", {-90,-10}, {-370,75}, .03}
    };
    for (int i = 0; i < 3; ++i) {
        const double opacity = ramp(t, .7 + i*.28, .85 + i*.28);
        if (opacity <= 0)
            continue;
        const auto& stamp = stamps[i];
        const double q = smoothTwice((t - .75 - i*.28) / .75);
        p.save();
        p.setOpacity(p.opacity() * opacity);
        p.translate(mix(stamp.start + QPointF(panelX, 0), stamp.end, q)
                    - QPointF(0, std::sin(q*pi)*60));
        p.rotate(stamp.rotation*q*180/pi);
        const double scale = mix(.42, 1.25, q);
        p.scale(scale, scale);
        p.setFont(font(34, QFont::Bold));
        const QString text = QString::fromUtf8(stamp.text);
        const double width = QFontMetricsF(p.font()).horizontalAdvance(text) + 44;
        const QColor color(stamp.color);
        p.setPen(QPen(color, 3.6));
        p.setBrush(Qt::white);
        p.drawRoundedRect(QRectF(-width/2, -32, width, 64), 5, 5);
        p.setPen(color);
        p.drawText(QRectF(-width/2, -30, width, 64), Qt::AlignCenter, text);
        p.restore();
    }
}

QVector<Points> equation(double size) {
    const Points power = {{.12,.25},{.45,0},{.78,.27},{.5,.62},{.08,1},{.92,.96}};
    struct Glyph { Points points; double x, y, scale; };
    const Glyph glyphs[] = {
        {{{.85,.25},{.5,.06},{.12,.42},{.22,.88},{.55,.85},{.84,.3},{.84,.72},{1.02,.95}},0,0,1},
        {power,1.15,-.62,.5}, {{{0,.5},{1,.5}},2.1,0,.8}, {{{.5,0},{.5,1}},2.1,.1,.8},
        {{{.24,-.75},{.16,0},{.15,.9},{.6,.96},{.88,.52},{.52,.16},{.18,.5}},3.25,0,1},
        {power,4.3,-.62,.5}, {{{0,.3},{1,.28}},5.25,.05,.8}, {{{0,.72},{1,.7}},5.25,.05,.8},
        {{{.85,.2},{.5,.05},{.12,.45},{.35,.92},{.9,.8}},6.4,0,1}, {power,7.4,-.62,.5}
    };
    QVector<Points> result;
    for (const auto& glyph : glyphs) {
        Points points;
        for (QPointF pt : glyph.points)
            points.append((QPointF(glyph.x - 3.95, glyph.y - .4) + pt * glyph.scale) * size);
        result.append(curve(points, 14));
    }
    return result;
}

void formula(QPainter& p, const QVector<Points>& strokes, double fraction, double width, QColor color) {
    for (qsizetype i = 0; i < strokes.size(); ++i) {
        const double k = fraction * strokes.size() - i;
        if (k > 0)
            ink(p, strokes[i], width, color, trace(strokes[i], k), .35);
    }
}

void laser(QPainter& p, double t) {
    static const auto strokes = equation(92);
    p.save();
    p.translate(0, -20);
    formula(p, strokes, (t + .2)/1.3, 9, QColor("#F5F5F7"));
    const auto orbit = [](double n) {
        const double v = n*2.5 - 1.2;
        return QPointF(std::cos(v)*(415 + 10*std::sin(v*2.3)),
                       std::sin(v)*(135 + 8*std::cos(v*1.7)) - 18);
    };
    const double u = t - 1.2;
    if (u > 0) {
        const double trail = std::min(u, 1.15);
        struct Layer { double width, opacity; };
        for (const Layer layer : {Layer{34,.05}, {20,.1}, {10,.35}, {4.5,1}}) {
            for (int i = 0; i < 70; ++i) {
                const double q = 1 - i / 70.0;
                QColor color = layer.width < 5 ? QColor(255,235,235) : QColor(255,59,72);
                color.setAlphaF(layer.opacity*q);
                p.setPen(QPen(color, layer.width*(.35 + .65*q), Qt::SolidLine, Qt::FlatCap));
                p.drawLine(orbit(u - trail*i/70), orbit(u - trail*(i + 1)/70));
            }
        }
    }
    p.restore();
}

void themes(QPainter& p, double t) {
    static const auto strokes = equation(92 * .72);
    constexpr double w = 860, h = w*760/1280;
    const double k = smoothTwice(t / .9);
    const QRectF card(0, 0, w, h);
    QPainterPath border;
    border.addRoundedRect(card, 20, 20);
    p.save();
    p.setOpacity(p.opacity() * k);
    p.translate(-w/2, -50 + (1 - k)*70 - h/2);
    p.save();
    p.setClipPath(border, Qt::IntersectClip);
    p.drawImage(card, image("app-o"));
    const auto drawFormula = [&](QColor color) {
        p.save();
        p.translate(w/2, h/2 - 12);
        formula(p, strokes, (t - .3)/1.2, 7, color);
        p.restore();
    };
    drawFormula(QColor("#F5F5F7"));
    const double v = .5 + .5*std::sin(std::max(0.0, t - 1)*1.15 - pi/2);
    p.setClipRect(QRectF(0, 0, std::max(0.0, w*mix(-.06, 1.06, v)), h), Qt::IntersectClip);
    p.drawImage(card, image("app"));
    drawFormula(QColor("#3347D6"));
    p.restore();
    p.strokePath(border, QPen(QColor(255,255,255,46), 1.5));
    p.restore();
}

} // namespace

void paintScene(QPainter& p, int stop, double time) {
    using Scene = void (*)(QPainter&, double);
    static constexpr Scene scenes[] = {pencils, figures, notebooks, stamps, laser, themes};
    if (stop >= 1 && stop <= 6 && time > 0)
        scenes[stop - 1](p, time);
}

} // namespace finily::welcome
