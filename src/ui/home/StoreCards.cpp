#include "ui/home/StoreCards.h"

#include "core/Utils.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace finily {

namespace {

constexpr QSizeF kDrawn(100.0, 130.0); // la hoja en la que están pensados los dibujos
constexpr QSizeF kWidePage(160.0, 100.0);

} // namespace

// Lápiz de las miniaturas. Las medidas de cada dibujo son las de una hoja de 100 × 130; el lápiz las
// lleva a la hoja que toque sin deformar círculos, puntas ni líneas.
class StorePen {
public:
    StorePen(QPainter& p, const QTransform& place, const QColor& line, const QColor& ink, const QColor& tint)
        : m_p(p), m_place(place), m_round(std::sqrt(place.m11() * place.m22())), m_line(line), m_ink(ink), m_tint(tint) {
        m_p.setBrush(Qt::NoBrush);
        thin();
    }

    void thin() { m_p.setPen(QPen(m_line, 0.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); }
    void strong() { m_p.setPen(QPen(m_ink, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); }
    void line(qreal x1, qreal y1, qreal x2, qreal y2) { m_p.drawLine(at(x1, y1), at(x2, y2)); }
    void box(qreal x, qreal y, qreal w, qreal h, qreal r = 2) {
        m_p.drawRoundedRect(m_place.mapRect(QRectF(x, y, w, h)), r, r);
    }
    void circle(qreal x, qreal y, qreal r) { m_p.drawEllipse(at(x, y), r * m_round, r * m_round); }
    void path(const QPainterPath& path) { m_p.drawPath(m_place.map(path)); }
    void tint(qreal x, qreal y, qreal w, qreal h, qreal r = 2) {
        filled([&] { box(x, y, w, h, r); });
    }
    void dot(qreal x, qreal y, qreal r) {
        filled([&] { circle(x, y, r); });
    }
    // Título de la hoja: una barra de color, sin letras diminutas que no se leerían.
    void title(qreal w = 38) { tint(10, 9, w, 6, 3); }
    void lines(qreal x, qreal y, qreal w, int n, qreal step) {
        for (int i = 0; i < n; ++i)
            line(x, y + i * step, x + w, y + i * step);
    }
    void table(qreal x, qreal y, qreal w, qreal h, int cols, int rows, bool head = true) {
        if (head)
            tint(x, y, w, h / rows, 1);
        box(x, y, w, h, 1);
        for (int c = 1; c < cols; ++c)
            line(x + w * c / cols, y, x + w * c / cols, y + h);
        for (int r = 1; r < rows; ++r)
            line(x, y + h * r / rows, x + w, y + h * r / rows);
    }
    void arrow(qreal x1, qreal y1, qreal x2, qreal y2) {
        line(x1, y1, x2, y2);
        const QPointF from = at(x1, y1), tip = at(x2, y2);
        const qreal a = std::atan2(tip.y() - from.y(), tip.x() - from.x());
        for (const qreal d : {2.6, -2.6})
            m_p.drawLine(tip, tip + 4.0 * QPointF(std::cos(a + d), std::sin(a + d)));
    }

private:
    QPointF at(qreal x, qreal y) const { return m_place.map(QPointF(x, y)); }
    template <typename Draw>
    void filled(Draw draw) {
        m_p.save();
        m_p.setPen(Qt::NoPen);
        m_p.setBrush(m_tint);
        draw();
        m_p.restore();
    }

    QPainter& m_p;
    QTransform m_place;
    qreal m_round;
    QColor m_line, m_ink, m_tint;
};

namespace {

constexpr qreal kPi = std::numbers::pi;

// ---- organizar
void schedule(StorePen& s) { s.title(); s.table(20, 24, 70, 92, 5, 10); s.lines(10, 38, 6, 9, 9.2); }
void week(StorePen& s) {
    s.title();
    for (int i = 0; i < 8; ++i) {
        const qreal x = 10 + (i % 2) * 41, y = 24 + (i / 2) * 23.5;
        s.box(x, y, 39, 21.5); s.tint(x + 3, y + 3, 14, 4);
    }
}
void todo(StorePen& s) {
    s.title();
    for (int i = 0; i < 9; ++i) {
        if (i < 3) s.dot(13, 28 + i * 10.5, 3);
        s.circle(13, 28 + i * 10.5, 3); s.line(21, 31 + i * 10.5, 90, 31 + i * 10.5);
    }
}
void month(StorePen& s) { s.title(); s.table(10, 24, 80, 92, 7, 6); }
void day(StorePen& s) {
    s.title(30);
    s.lines(10, 28, 46, 12, 8);
    s.tint(62, 24, 28, 36); s.box(62, 24, 28, 36);
    s.box(62, 68, 28, 48);
}
void habits(StorePen& s) {
    s.title();
    for (int r = 0; r < 8; ++r) {
        s.line(10, 31 + r * 11, 34, 31 + r * 11);
        for (int c = 0; c < 7; ++c) {
            if ((r * 3 + c * 2) % 5 < 2) s.dot(42 + c * 8, 29 + r * 11, 2.8);
            s.circle(42 + c * 8, 29 + r * 11, 2.8);
        }
    }
}
void goals(StorePen& s) {
    s.title(46);
    for (int i = 0; i < 12; ++i) {
        const qreal x = 10 + (i % 3) * 28, y = 24 + (i / 3) * 24;
        s.tint(x, y, 24, 5); s.box(x, y, 24, 20);
    }
}
void budget(StorePen& s) { s.title(32); s.table(10, 24, 80, 70, 4, 9); s.tint(54, 102, 36, 14); s.box(54, 102, 36, 14); }
void meals(StorePen& s) {
    s.title(34);
    for (int i = 0; i < 7; ++i) {
        s.tint(10, 24 + i * 13.5, 16, 10.5);
        s.box(10, 24 + i * 13.5, 80, 10.5);
    }
}

// ---- apuntes
void cornell(StorePen& s) { s.tint(8, 18, 24, 80, 0); s.lines(38, 30, 52, 8, 8.5); s.strong(); s.line(8, 18, 92, 18); s.line(32, 18, 32, 98); s.line(8, 98, 92, 98); }
void cards(StorePen& s) {
    for (int i = 0; i < 8; ++i) {
        const qreal x = 10 + (i % 2) * 41, y = 11 + (i / 2) * 27.5;
        s.tint(x, y, 39, 6); s.box(x, y, 39, 25, 3);
    }
}
void twoColumns(StorePen& s) {
    for (int i = 0; i < 13; ++i) s.line(8, 14 + i * 8.5, 92, 14 + i * 8.5);
    for (int i = 0; i < 11; ++i) s.line(8 + i * 8.4, 14, 8 + i * 8.4, 116);
    s.tint(48.5, 8, 3, 114, 1);
}
void school(StorePen& s) { s.lines(6, 26, 88, 12, 8); s.tint(6, 16, 88, 2.4, 1); s.tint(20, 8, 2.4, 114, 1); }
void mindMap(StorePen& s) {
    const QPointF ends[] = {{22, 28}, {78, 28}, {18, 66}, {82, 66}, {24, 104}, {76, 104}};
    for (const QPointF& e : ends) {
        QPainterPath p(QPointF(50, 66));
        p.cubicTo(QPointF(50, e.y()), QPointF(e.x(), 66), e);
        s.path(p);
    }
    for (const QPointF& e : ends) { s.tint(e.x() - 12, e.y() - 6, 24, 12, 6); s.box(e.x() - 12, e.y() - 6, 24, 12, 6); }
    s.tint(33, 56, 34, 20, 10); s.strong(); s.box(33, 56, 34, 20, 10);
}
void timeline(StorePen& s) {
    s.title();
    s.strong(); s.line(50, 24, 50, 118); s.thin();
    for (int i = 0; i < 5; ++i) {
        const qreal y = 32 + i * 19;
        s.box(i % 2 ? 57 : 10, y - 6, 33, 12); s.dot(50, y, 3.4); s.circle(50, y, 3.4);
    }
}
void compare(StorePen& s) { s.title(50); s.table(10, 24, 80, 92, 3, 6); }
void reading(StorePen& s) {
    s.title(44);
    s.tint(10, 24, 28, 38); s.box(10, 24, 28, 38);
    s.lines(45, 29, 45, 4, 9); s.lines(10, 74, 80, 5, 10);
}
void braces(StorePen& s) {
    const auto brace = [&](qreal x, qreal y, qreal h) {
        QPainterPath p(QPointF(x + 5, y - h));
        p.cubicTo(x, y - h, x + 5, y, x, y);
        p.cubicTo(x + 5, y, x, y + h, x + 5, y + h);
        s.path(p);
    };
    s.tint(7, 59, 21, 12); s.box(7, 59, 21, 12);
    s.strong(); brace(32, 65, 42); s.thin();
    for (const qreal y : {27.0, 65.0, 103.0}) {
        s.box(41, y - 5, 19, 10); brace(64, y, 12); s.lines(73, y - 9, 18, 3, 9);
    }
}
void glossary(StorePen& s) {
    s.title(30);
    for (int i = 0; i < 7; ++i) { s.tint(10, 25 + i * 13.5, 22, 6, 3); s.lines(38, 28 + i * 13.5, 52, 2, 5); }
}

// ---- ciencias
void graphPaper(StorePen& s) {
    for (int i = 0; i <= 20; i += 4) s.tint(9.4 + i * 4, 15, 1.2, 100, 0);
    for (int i = 0; i <= 25; i += 5) s.tint(10, 14.4 + i * 4, 80, 1.2, 0);
    for (int i = 0; i <= 20; ++i) s.line(10 + i * 4, 15, 10 + i * 4, 115);
    for (int i = 0; i <= 25; ++i) s.line(10, 15 + i * 4, 90, 15 + i * 4);
}
void isometric(StorePen& s) {
    const qreal t = std::tan(kPi / 6), h = 80 * t;
    for (int i = 0; i <= 8; ++i) s.line(10 + i * 10, 15, 10 + i * 10, 115);
    for (qreal y = 15; y <= 115 - h; y += 10 * t * 2) { s.line(10, y, 90, y + h); s.line(10, y + h, 90, y); }
    QPainterPath cube(QPointF(50, 42)); cube.lineTo(70, 53.5); cube.lineTo(70, 76.5); cube.lineTo(50, 88); cube.lineTo(30, 76.5);
    cube.lineTo(30, 53.5); cube.closeSubpath(); cube.moveTo(30, 53.5); cube.lineTo(50, 65); cube.lineTo(70, 53.5);
    cube.moveTo(50, 65); cube.lineTo(50, 88);
    s.strong(); s.path(cube);
}
void axes(StorePen& s) {
    for (int i = 0; i <= 10; ++i) { s.line(10 + i * 8, 25, 10 + i * 8, 105); s.line(10, 25 + i * 8, 90, 25 + i * 8); }
    s.strong(); s.arrow(8, 65, 93, 65); s.arrow(50, 108, 50, 20);
}
void fourAxes(StorePen& s) {
    for (const qreal x : {29.0, 71.0})
        for (const qreal y : {36.0, 94.0}) {
            s.thin(); s.box(x - 18, y - 24, 36, 48);
            s.strong(); s.arrow(x - 15, y, x + 15, y); s.arrow(x, y + 20, x, y - 20);
        }
}
void numberLine(StorePen& s) {
    for (int r = 0; r < 5; ++r) {
        const qreal y = 24 + r * 21;
        s.strong(); s.arrow(8, y, 92, y); s.thin();
        for (int i = 0; i < 9; ++i) s.line(14 + i * 9, y - 3, 14 + i * 9, y + 3);
        s.dot(14 + ((r * 4 + 2) % 9) * 9, y, 3);
    }
}
void polar(StorePen& s) {
    for (int i = 1; i <= 5; ++i) s.circle(50, 65, i * 8.4);
    for (int i = 0; i < 12; ++i)
        s.line(50, 65, 50 + 42 * std::cos(i * kPi / 6), 65 + 42 * std::sin(i * kPi / 6));
    s.strong(); s.line(8, 65, 92, 65); s.line(50, 23, 50, 107);
}
void venn(StorePen& s) {
    s.title(); s.dot(37, 58, 25); s.dot(63, 58, 25); s.dot(50, 82, 25);
    s.strong(); s.circle(37, 58, 25); s.circle(63, 58, 25); s.circle(50, 82, 25);
}
void lab(StorePen& s) {
    s.title(48); s.lines(10, 27, 80, 3, 8);
    s.tint(10, 52, 38, 30); s.box(10, 52, 38, 30); s.table(53, 52, 37, 30, 3, 4); s.lines(10, 92, 80, 4, 8);
}
void hexagons(StorePen& s) {
    constexpr qreal r = 8.2;
    const qreal dx = r * std::sqrt(3.0);
    for (int row = 0; row < 9; ++row)
        for (int c = 0; c < 6 - row % 2; ++c) {
            QPolygonF hex;
            const qreal cx = 14 + c * dx + (row % 2) * dx / 2, cy = 16 + row * r * 1.5;
            for (int k = 0; k <= 6; ++k)
                hex << QPointF(cx + r * std::sin(k * kPi / 3), cy + r * std::cos(k * kPi / 3));
            QPainterPath p;
            p.addPolygon(hex);
            s.path(p);
        }
}
void solved(StorePen& s) {
    s.title(30);
    s.tint(10, 22, 80, 22); s.box(10, 22, 80, 22);
    s.box(10, 50, 24, 48); s.lines(41, 56, 49, 6, 8); s.strong(); s.box(54, 104, 36, 14);
}
void freeBody(StorePen& s) {
    for (const qreal y : {38.0, 94.0}) {
        s.thin(); s.box(10, y - 27, 80, 52);
        s.tint(41, y - 9, 18, 16); s.strong(); s.box(41, y - 9, 18, 16);
        s.arrow(50, y - 9, 50, y - 23); s.arrow(50, y + 7, 50, y + 21); s.arrow(59, y - 1, 80, y - 1); s.arrow(41, y - 1, 22, y - 1);
    }
}

// ---- clase
void classBoard(StorePen& s) { s.tint(10, 11, 80, 12); s.box(10, 11, 80, 12); s.box(10, 28, 56, 88); s.box(70, 28, 20, 42); s.box(70, 74, 20, 42); }
void lesson(StorePen& s) {
    s.title(44); s.table(10, 22, 80, 14, 3, 1, false);
    for (int i = 0; i < 3; ++i) { s.tint(10, 43 + i * 26, 80, 6); s.box(10, 43 + i * 26, 80, 22); }
}
void attendance(StorePen& s) { s.title(34); s.table(10, 24, 26, 92, 1, 11); s.table(36, 24, 54, 92, 9, 11); }
void grades(StorePen& s) { s.title(46); s.table(10, 24, 80, 92, 5, 10); s.tint(74, 24, 16, 92, 1); }
void rubric(StorePen& s) { s.title(28); s.table(10, 24, 80, 92, 5, 5); s.tint(10, 24, 16, 92, 1); }
void kwl(StorePen& s) {
    s.title(52);
    for (int i = 0; i < 3; ++i) { s.tint(10 + i * 28, 24, 24, 11); s.box(10 + i * 28, 24, 24, 92); s.lines(13 + i * 28, 46, 18, 8, 8); }
}
void exitTicket(StorePen& s) {
    for (const qreal y : {12.0, 69.0}) {
        s.tint(12, y, 76, 10); s.box(12, y, 76, 49, 4); s.lines(18, y + 20, 64, 3, 9);
        for (int i = 0; i < 3; ++i) s.circle(22 + i * 9, y + 43.5, 2.8);
    }
}
void groups(StorePen& s) {
    s.title();
    for (int i = 0; i < 6; ++i) {
        const qreal x = 10 + (i % 2) * 42, y = 24 + (i / 2) * 32;
        s.tint(x, y, 38, 7); s.box(x, y, 38, 28); s.lines(x + 4, y + 13, 30, 3, 5.5);
    }
}
void seats(StorePen& s) {
    s.tint(30, 10, 40, 9); s.box(30, 10, 40, 9);
    for (int i = 0; i < 20; ++i) s.box(11 + (i % 4) * 21, 30 + (i / 4) * 18, 15, 11);
}

// ---- crear
void music(StorePen& s) { for (int i = 0; i < 6; ++i) { s.lines(10, 14 + i * 18.5, 80, 5, 2.8); s.line(10, 14 + i * 18.5, 10, 25.2 + i * 18.5); } }
void storyboard(StorePen& s) {
    for (int i = 0; i < 6; ++i) {
        const qreal x = 10 + (i % 2) * 42, y = 11 + (i / 2) * 37;
        s.tint(x, y, 38, 22); s.box(x, y, 38, 22); s.lines(x, y + 27, 38, 2, 4.5);
    }
}
void calligraphy(StorePen& s) {
    for (int i = 0; i < 5; ++i) {
        const qreal y = 14 + i * 21.5;
        s.tint(10, y + 5, 80, 6, 0); s.lines(10, y, 80, 4, 5.3);
        for (int k = 0; k < 6; ++k) s.line(18 + k * 13, y + 16, 23 + k * 13, y);
    }
}
void comic(StorePen& s) {
    s.strong(); s.tint(10, 11, 80, 32, 1); s.box(10, 11, 80, 32, 1); s.box(10, 47, 34, 34, 1); s.box(48, 47, 42, 34, 1);
    s.box(10, 85, 50, 33, 1); s.box(64, 85, 26, 33, 1); s.thin(); s.circle(26, 22, 7); s.circle(76, 58, 7);
}
void ideas(StorePen& s) {
    const QPointF at[] = {{11, 14}, {41, 20}, {68, 12}, {15, 50}, {47, 56}, {70, 46}, {12, 88}, {40, 92}, {68, 82}};
    for (const QPointF& p : at) { s.tint(p.x(), p.y(), 22, 22); s.lines(p.x() + 4, p.y() + 8, 14, 2, 6); }
}
void moodboard(StorePen& s) {
    s.tint(10, 11, 46, 50); s.box(10, 11, 46, 50); s.box(60, 11, 30, 28); s.tint(60, 43, 30, 40); s.box(60, 43, 30, 40);
    s.box(10, 65, 46, 26);
    for (int i = 0; i < 5; ++i) { s.dot(18 + i * 16, 106, 6); s.circle(18 + i * 16, 106, 6); }
}

// ---- proyectos
void kanban(StorePen& s) {
    s.title();
    for (int c = 0; c < 3; ++c) {
        s.box(10 + c * 28, 24, 24, 92);
        for (int r = 0; r < 4 - c; ++r) { s.tint(12.5 + c * 28, 29 + r * 19, 19, 15); s.box(12.5 + c * 28, 29 + r * 19, 19, 15); }
    }
}
void swot(StorePen& s) {
    s.title(24);
    for (int i = 0; i < 4; ++i) {
        const qreal x = 10 + (i % 2) * 41, y = 24 + (i / 2) * 47;
        s.tint(x, y, 39, 9); s.box(x, y, 39, 45); s.lines(x + 5, y + 17, 29, 3, 9);
    }
}
void fishbone(StorePen& s) {
    s.strong(); s.arrow(8, 65, 73, 65); s.tint(74, 55, 18, 20); s.box(74, 55, 18, 20); s.thin();
    for (int i = 0; i < 3; ++i)
        for (const int d : {-1, 1}) {
            const qreal x = 26 + i * 20;
            s.line(x, 65, x - 11, 65 + d * 35); s.line(x - 5, 65 + d * 16, x - 15, 65 + d * 16);
            s.tint(x - 19, 65 + d * 40 - 4, 16, 8);
        }
}
void flow(StorePen& s) {
    s.tint(35, 10, 30, 13, 6.5); s.box(35, 10, 30, 13, 6.5); s.arrow(50, 23, 50, 32); s.box(33, 33, 34, 15); s.arrow(50, 48, 50, 57);
    QPainterPath d(QPointF(50, 58)); d.lineTo(68, 71); d.lineTo(50, 84); d.lineTo(32, 71); d.closeSubpath(); s.path(d);
    s.arrow(50, 84, 50, 101); s.tint(35, 102, 30, 13, 6.5); s.box(35, 102, 30, 13, 6.5);
    s.line(68, 71, 82, 71); s.line(82, 71, 82, 40.5); s.arrow(82, 40.5, 68, 40.5);
}
void gantt(StorePen& s) {
    s.title(); s.table(10, 24, 80, 92, 8, 9, false);
    for (int i = 0; i < 8; ++i) s.tint(12 + i * 7, 36.5 + i * 10.2, 14 + (i * 7) % 11, 5.6, 2.8);
}
void meeting(StorePen& s) {
    s.title(32); s.table(10, 22, 80, 14, 2, 1, false); s.lines(10, 48, 80, 4, 8);
    for (int i = 0; i < 4; ++i) { s.box(10, 84 + i * 9, 5, 5, 1); s.line(20, 88 + i * 9, 90, 88 + i * 9); }
}

} // namespace

const QStringList& storeCategories() {
    static const QStringList names = {QStringLiteral("Organizar"), QStringLiteral("Apuntes"), QStringLiteral("Ciencias"),
                                      QStringLiteral("Clase"), QStringLiteral("Crear"), QStringLiteral("Proyectos")};
    return names;
}

const QVector<StoreTemplate>& storeTemplates() {
    using Wide = StoreTemplate::Wide;
    static const QVector<StoreTemplate> items = {
        {0, QStringLiteral("Horario"), schedule, true},
        {0, QStringLiteral("Plan de la semana"), week, true},
        {0, QStringLiteral("Pendientes"), todo, true},
        {0, QStringLiteral("Calendario del mes"), month},
        {0, QStringLiteral("Plan del día"), day},
        {0, QStringLiteral("Hábitos"), habits},
        {0, QStringLiteral("Metas del año"), goals},
        {0, QStringLiteral("Gastos del mes"), budget},
        {0, QStringLiteral("Menú de la semana"), meals},

        {1, QStringLiteral("Apuntes Cornell"), cornell, true},
        {1, QStringLiteral("Fichas de repaso"), cards, true},
        {1, QStringLiteral("Dos columnas"), twoColumns, true, Wide::Crop},
        {1, QStringLiteral("Escolar"), school, true},
        {1, QStringLiteral("Mapa mental"), mindMap},
        {1, QStringLiteral("Línea de tiempo"), timeline},
        {1, QStringLiteral("Cuadro comparativo"), compare},
        {1, QStringLiteral("Resumen de lectura"), reading},
        {1, QStringLiteral("Cuadro de llaves"), braces},
        {1, QStringLiteral("Glosario"), glossary},

        {2, QStringLiteral("Milimetrado"), graphPaper, true, Wide::Crop},
        {2, QStringLiteral("Isométrica"), isometric, true, Wide::Crop},
        {2, QStringLiteral("Plano cartesiano"), axes, false, Wide::Whole},
        {2, QStringLiteral("Cuatro planos"), fourAxes},
        {2, QStringLiteral("Recta numérica"), numberLine},
        {2, QStringLiteral("Papel polar"), polar, false, Wide::Whole},
        {2, QStringLiteral("Conjuntos"), venn},
        {2, QStringLiteral("Problema resuelto"), solved},
        {2, QStringLiteral("Diagrama de fuerzas"), freeBody},
        {2, QStringLiteral("Informe de laboratorio"), lab},
        {2, QStringLiteral("Química orgánica"), hexagons, false, Wide::Crop},

        {3, QStringLiteral("Pizarra del profe"), classBoard, true},
        {3, QStringLiteral("Plan de clase"), lesson},
        {3, QStringLiteral("Asistencia"), attendance},
        {3, QStringLiteral("Registro de notas"), grades},
        {3, QStringLiteral("Rúbrica"), rubric},
        {3, QStringLiteral("Sé, quiero saber, aprendí"), kwl},
        {3, QStringLiteral("Boleto de salida"), exitTicket},
        {3, QStringLiteral("Grupos de trabajo"), groups},
        {3, QStringLiteral("Plano del aula"), seats},

        {4, QStringLiteral("Pentagrama"), music},
        {4, QStringLiteral("Guion gráfico"), storyboard},
        {4, QStringLiteral("Caligrafía"), calligraphy},
        {4, QStringLiteral("Cómic"), comic},
        {4, QStringLiteral("Lluvia de ideas"), ideas},
        {4, QStringLiteral("Tablero de inspiración"), moodboard},

        {5, QStringLiteral("Tablero de tareas"), kanban},
        {5, QStringLiteral("FODA"), swot},
        {5, QStringLiteral("Causa y efecto"), fishbone},
        {5, QStringLiteral("Diagrama de flujo"), flow},
        {5, QStringLiteral("Cronograma"), gantt},
        {5, QStringLiteral("Acta de reunión"), meeting},
    };
    return items;
}

// Lleva el dibujo de 100 × 130 a la hoja acostada.
static QTransform placeOnWidePage(StoreTemplate::Wide wide) {
    if (wide == StoreTemplate::Wide::Spread)
        return QTransform::fromScale(kWidePage.width() / kDrawn.width(), kWidePage.height() / kDrawn.height());
    const qreal k = wide == StoreTemplate::Wide::Crop ? kWidePage.width() / kDrawn.width() : 0.95;
    return QTransform::fromTranslate((kWidePage.width() - k * kDrawn.width()) / 2.0, (kWidePage.height() - k * kDrawn.height()) / 2.0)
               .scale(k, k);
}

StoreCard::StoreCard(const StoreTemplate& item, QWidget* parent)
    : ObjectCard(parent), m_item(item) {
    setShowMoreButton(false);
}

QString StoreCard::detailText() const {
    return m_item.included ? QStringLiteral("Incluida") : QStringLiteral("Próximamente");
}

void StoreCard::paintTile(QPainter& painter, const QRectF& tile) {
    // La hoja asoma desde abajo, centrada, y sube un poco al pasar el cursor.
    const bool lying = tabletUi(); // en la tableta las hojas son acostadas, como la pantalla
    const QSizeF sheet = lying ? kWidePage : kDrawn;
    const qreal scale = std::min(tile.height() * 0.86 / sheet.height(), tile.width() * 0.84 / sheet.width());
    const qreal w = sheet.width() * scale, h = sheet.height() * scale;
    const QRectF page(tile.center().x() - w / 2, tile.center().y() - h / 2 - 2.0 * hoverProgress(), w, h);
    const QColor paper = m_dark ? QColor(0x1C, 0x1C, 0x1F) : QColor(Qt::white);
    painter.setPen(QPen(sheetColors(m_dark).edge, 1.0));
    painter.setBrush(paper);
    painter.drawRoundedRect(page, 5, 5);
    painter.save();
    static constexpr int kTints[] = {3, 4, 2, 5, 0, 6}; // un color por categoría
    const QColor hue = tokens::folderColor(kTints[m_item.category]).body2;
    const auto mix = [t = m_dark ? 0.42f : 0.5f](float over, float under) { return over * t + under * (1.0f - t); };
    const QColor tint = QColor::fromRgbF(mix(hue.redF(), paper.redF()), mix(hue.greenF(), paper.greenF()), mix(hue.blueF(), paper.blueF()));
    const QColor line = m_dark ? QColor(255, 255, 255, 84) : QColor(30, 34, 48, 84);
    const QColor ink = m_dark ? QColor(255, 255, 255, 190) : QColor(30, 34, 48, 190);
    painter.translate(page.topLeft());
    painter.scale(scale, scale);
    painter.setClipRect(QRectF(QPointF(), sheet), Qt::IntersectClip);
    StorePen pen(painter, lying ? placeOnWidePage(m_item.wide) : QTransform(), line, ink, tint);
    m_item.paint(pen);
    painter.restore();
}

} // namespace finily
