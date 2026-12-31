#include "WelcomeDrawing.h"

#include <QHash>

namespace finily::welcome {

Points curve(const Points& points, int samples) {
    Points result;
    for (qsizetype i = 0; i + 1 < points.size(); ++i) {
        const QPointF a = points[std::max<qsizetype>(0, i - 1)];
        const QPointF b = points[i];
        const QPointF c = points[i + 1];
        const QPointF d = points[std::min(points.size() - 1, i + 2)];
        for (int j = 0; j < samples; ++j) {
            const double t = double(j) / samples;
            result.append(b + .5 * ((c - a) * t + (2*a - 5*b + 4*c - d) * (t*t)
                           + (3*b - a - 3*c + d) * (t*t*t)));
        }
    }
    result.append(points.last());
    return result;
}

Trace trace(const Points& points, double fraction) {
    const double n = (points.size() - 1) * unit(fraction);
    const auto i = qsizetype(n);
    return {i, mix(points[i], points[std::min(points.size() - 1, i + 1)], n - i)};
}

void ink(QPainter& p, const Points& points, double width, QColor color,
         Trace end, double pressure, const QRectF& clip) {
    QPen stroke(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    double previousWidth = width;
    for (qsizetype i = 1; i <= end.index; ++i) {
        const QPointF a = points[i - 1], b = points[i], delta = b - a;
        const double distance = length(delta);
        const double slope = distance > 0 ? delta.y() / distance : 0;
        previousWidth = mix(previousWidth, width * (1 - pressure*.5 + pressure*std::max(-.4, slope)), .12);
        if (!clip.isNull() && ((a.x() < clip.left() && b.x() < clip.left())
            || (a.x() > clip.right() && b.x() > clip.right())
            || (a.y() < clip.top() && b.y() < clip.top())
            || (a.y() > clip.bottom() && b.y() > clip.bottom())))
            continue;
        stroke.setWidthF(previousWidth);
        p.setPen(stroke);
        p.drawLine(a, b);
    }
    if (points[end.index] != end.tip) {
        stroke.setWidthF(previousWidth);
        p.setPen(stroke);
        p.drawLine(points[end.index], end.tip);
    }
}

namespace {
QHash<QByteArray, QImage>& imageCache() {
    static QHash<QByteArray, QImage> images;
    return images;
}
} // namespace

const QImage& image(const char* name) {
    auto& images = imageCache();
    const auto it = images.constFind(name);
    if (it != images.cend())
        return it.value();
    return images.insert(name, QImage(QStringLiteral(":/bienvenida/a/%1.png")
                                     .arg(QString::fromLatin1(name)))).value();
}

void clearImages() {
    imageCache().clear();
}

void pen(QPainter& p, const char* name, QPointF tip, double height, double opacity, double angle) {
    if (opacity <= .01)
        return;
    p.save();
    p.setOpacity(p.opacity() * opacity);
    p.translate(tip);
    p.rotate(angle * 180 / pi);
    const double width = height / 3;
    p.drawImage(QRectF(-width/2, -height*.012, width, height), image(name));
    p.restore();
}

QFont font(double pixels, QFont::Weight weight, double tracking) {
    QFont result(QStringLiteral("Inter Variable"));
    result.setPixelSize(qRound(pixels));
    result.setWeight(weight);
    // CSS selects Inter's optical size from the logical pixel size.
    const double opticalSize = std::clamp(pixels, 14.0, 32.0);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    result.setVariableAxis("opsz", float(opticalSize));
    result.setVariableAxis("wght", float(weight));
#else
    // Qt 6.4 cannot set variable axes. Approximate Inter's narrower display metrics.
    result.setStretch(qRound(100 - .4*(opticalSize - 14)));
#endif
    result.setHintingPreference(QFont::PreferNoHinting);
    result.setLetterSpacing(QFont::AbsoluteSpacing, tracking);
    return result;
}

} // namespace finily::welcome
