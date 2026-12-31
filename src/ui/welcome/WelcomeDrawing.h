#pragma once

#include <QColor>
#include <QFont>
#include <QImage>
#include <QPainter>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace finily::welcome {

using Points = QVector<QPointF>;
inline constexpr double pi = std::numbers::pi;
inline double unit(double x) { return std::clamp(x, 0.0, 1.0); }
inline double smooth(double x) { x = unit(x); return x * x * (3 - 2 * x); }
inline double smoothTwice(double x) { return smooth(smooth(x)); }
inline double ramp(double t, double a, double b) { return smooth((t - a) / (b - a)); }
inline double mix(double a, double b, double k) { return a + (b - a) * k; }
inline QPointF mix(QPointF a, QPointF b, double k) { return a + (b - a) * k; }
inline double length(QPointF p) { return std::hypot(p.x(), p.y()); }

struct Trace {
    qsizetype index;
    QPointF tip;
};

Points curve(const Points& points, int samples = 22);
Trace trace(const Points& points, double fraction);
void ink(QPainter& p, const Points& points, double width, QColor color,
         Trace trace, double pressure = .55, const QRectF& clip = {});
void pen(QPainter& p, const char* name, QPointF tip, double height,
         double opacity = 1, double angle = 3.72);
const QImage& image(const char* name);
void clearImages();
QFont font(double pixels, QFont::Weight weight = QFont::Medium, double tracking = 0);
void paintScene(QPainter& p, int stop, double time);

} // namespace finily::welcome
