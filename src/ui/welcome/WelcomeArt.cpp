#include "WelcomeArt.h"
#include "WelcomeDrawing.h"

#include <QLinearGradient>
#include <QPainterPath>
#include <array>
#include <limits>

namespace finily::welcome {
namespace {

constexpr Stop stops[] = {
    {{-290,66},{-250,66}},
    {{60,59},{32,79},false,"Cada lápiz escribe distinto","Aprieta y la tinta engorda, como en papel."},
    {{205,215},{222,196},false,"Tus figuras salen perfectas","Dibuja a mano, deja quieto el lápiz un momento y Finily las endereza."},
    {{328,213},{300,187},false,"Todos tus cursos, a la vista","Cuadernos, pizarras y PDF para escribir encima."},
    {{376,215},{394,190},false,"Lo que más usas, a un toque","Sellos, fórmulas, pegatinas y tus propias imágenes."},
    {{447,36},{440,60},true,"Que todos miren ahí","El láser señala en clase y se borra solo."},
    {{484,213},{478,188},true,"De día o de noche","Papel claro o pizarra oscura, como prefieras."},
    {{640,236},{290,190}}
};

struct Signature {
    Points path = curve({
        {-330,66},{-250,66},{-160,66},{-60,68},{40,62},{125,49},{196,44},{210,51},
        {196,60},{158,57},{122,64},{108,96},{94,132},{78,170},{64,206},{50,230},
        {38,232},{42,208},{62,172},{90,144},{130,133},{172,134},{203,146},{200,176},
        {195,202},{205,215},{226,198},{248,162},{263,146},{259,176},{253,210},{261,180},
        {283,152},{306,146},{316,162},{312,190},{314,210},{328,213},{348,194},{366,162},
        {375,147},{370,178},{366,204},{376,215},{396,198},{422,150},{446,92},{456,52},
        {447,36},{433,56},{421,110},{413,170},{417,206},{431,214},{450,194},{467,160},
        {475,146},{469,174},{470,202},{484,213},{506,194},{526,160},{535,146},{522,192},
        {505,242},{482,284},{456,294},{447,276},{472,252},{520,236},{580,230},{640,236}
    });
    QVector<double> lengths{0};
    std::array<double, lastStop + 1> markers{};

    Signature() {
        for (qsizetype i = 1; i < path.size(); ++i)
            lengths.append(lengths.last() + length(path[i] - path[i - 1]));
        for (int i = 0; i < lastStop; ++i)
            markers[i] = nearest(stops[i].tip, i > 0 ? markers[i - 1] : 0);
        markers.back() = lengths.last();
    }

    double nearest(QPointF point, double after = 0) const {
        double best = std::numeric_limits<double>::infinity(), distance = 0;
        for (qsizetype i = 0; i < path.size(); ++i) {
            if (lengths[i] < after)
                continue;
            const double error = length(path[i] - point);
            if (error < best - .01) {
                best = error;
                distance = lengths[i];
            }
        }
        return distance;
    }

    Trace at(double distance) const {
        const auto upper = std::upper_bound(lengths.cbegin(), lengths.cend(), distance);
        const qsizetype end = std::clamp<qsizetype>(upper - lengths.cbegin(), 1, path.size() - 1);
        const qsizetype start = end - 1;
        const double k = unit((distance - lengths[start]) / (lengths[end] - lengths[start]));
        return {start, mix(path[start], path[end], k)};
    }

    double installed(double width) const { return nearest({-250 + width/28 + 3, 66}); }
};

const Signature& signature() {
    static const Signature value;
    return value;
}

double sceneScale(QSizeF size) {
    return std::clamp(std::min(size.width()/1440, size.height()/820), .6, 1.15);
}

QColor paper(bool night) { return night ? QColor("#0F1014") : QColor(Qt::white); }

struct Camera {
    QPointF center;
    QPointF viewportCenter;
    double zoom;

    QPointF map(QPointF point) const { return (point - center)*zoom + viewportCenter; }
};

QPointF drawSignature(QPainter& p, QSizeF size, const Camera& camera,
                      Trace end, double width, QColor color) {
    const Signature& sig = signature();
    Points screen;
    screen.reserve(end.index + 1);
    for (qsizetype i = 0; i <= end.index; ++i)
        screen.append(camera.map(sig.path[i]));
    const QPointF tip = camera.map(end.tip);
    ink(p, screen, width, color, {end.index, tip}, .55,
        QRectF(QPointF(), size).adjusted(-60,-60,60,60));
    return tip;
}

void finish(QPainter& p, const Camera& camera, double v, double width, double height) {
    constexpr QPointF dots[] = {{214,104},{384,104}};
    constexpr QPointF points[] = {{640,236}, dots[0], dots[0], dots[1], dots[1], {470,-40}};
    constexpr double times[] = {0, .7, .95, 1.35, 1.6, 2.4};
    int i = 0;
    while (i < 4 && v > times[i + 1])
        ++i;
    const double q = smoothTwice((v - times[i]) / (times[i + 1] - times[i]));
    const QPointF tip = mix(points[i], points[i + 1], q)
        - QPointF(0, i % 2 ? 0 : std::sin(q*pi)*22);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#3347D6"));
    for (int j = 0; j < 2; ++j) {
        const double radius = width*.82*smoothTwice((v - .7 - j*.65)/.22);
        if (radius > 0)
            p.drawEllipse(camera.map(dots[j]), radius, radius);
    }
    pen(p, "pluma", camera.map(tip), height, 1 - ramp(v, 1.8, 2.4));
}

} // namespace

const Stop& stop(int index) { return stops[index]; }

double sceneEnd(int index) {
    constexpr double end[] = {0, 2.3, 2.9, 1.2, 2.1,
                               std::numeric_limits<double>::infinity(),
                               std::numeric_limits<double>::infinity(), 2.4};
    return end[index];
}

bool paintRide(QPainter& p, QSizeF size, int from, int to, double t) {
    const double W = size.width(), H = size.height();
    const double duration = rideSeconds(to), u = unit(t / duration);
    const double e = u < .5 ? 4*u*u*u : 1 - std::pow(2 - 2*u, 3)/2;
    const double finalZoom = std::min(W*.66/640, H*.62/290);
    const double aZoom = from == lastStop ? finalZoom : 14;
    const double bZoom = to == lastStop ? finalZoom : 14;
    const Signature& sig = signature();
    const double installerWidth = std::min(760.0, W - 24);
    const double start = from == 0 ? sig.installed(installerWidth) : sig.markers[from];
    const Trace end = sig.at(mix(start, sig.markers[to], e));
    const QPointF center = mix(mix(stop(from).camera, end.tip, smooth(u/.32)),
                               stop(to).camera, smoothTwice((u - .5)/.5));
    const double zoomEase = to == lastStop ? smoothTwice((u - .25)/.75)
        : from == lastStop ? smoothTwice(u/.7) : e;
    const double dip = to == lastStop || from == lastStop || u == 1 ? 0 : .42*std::sin(pi*u);
    const Camera camera{center, {W/2, H/2 + (from == 0 ? 26*(1 - e) : 0)},
                        std::exp(mix(std::log(aZoom), std::log(bZoom), zoomEase)) * (1 - dip)};
    const QRectF viewport(QPointF{}, size);
    const QPointF tip = camera.map(end.tip);
    p.save();
    if (from == 0) {
        const double opening = smoothTwice((t + .42)/1.25);
        if (opening < 1) {
            p.fillRect(viewport, QColor("#CBD3DE"));
            const double w = mix(installerWidth, W, opening), h = mix(460, H, opening);
            QPainterPath window;
            window.addRoundedRect(QRectF((W-w)/2,(H-h)/2,w,h), 28*(1-opening), 28*(1-opening));
            p.setClipPath(window, Qt::IntersectClip);
        }
    }
    const bool nightFrom = stop(from).night, nightTo = stop(to).night;
    bool night = nightTo;
    p.fillRect(viewport, paper(nightFrom));
    if (nightFrom != nightTo) {
        const double r = smoothTwice((u - (to == lastStop ? .05 : .45))/.5);
        if (r > 0) {
            p.setPen(Qt::NoPen);
            p.setBrush(paper(nightTo));
            p.drawEllipse(tip, r*std::hypot(W,H)*1.05, r*std::hypot(W,H)*1.05);
        }
        night = r > .45 ? nightTo : nightFrom;
    }
    const double z = sceneScale(size);
    const double finalWeight = to == lastStop ? smoothTwice((u - .3)/.7)
        : from == lastStop ? 1 - smoothTwice(u/.6) : 0;
    const double width = mix(8*z, std::max(8.0, finalZoom*11), finalWeight);
    const double fade = to == lastStop ? 0 : (from == lastStop || from == 0)
        ? ramp(u,.8,1) : std::max(1 - ramp(u,0,.2), ramp(u,.8,1));
    const auto channel = [fade](int a, int b) { return int(std::lround(mix(a, b, fade))); };
    drawSignature(p, size, camera, end, width, night
        ? QColor(channel(245,44),channel(245,46),channel(247,54))
        : QColor(channel(29,228),channel(29,231),channel(31,237)));
    if (fade > 0) {
        QColor clear = paper(night), opaque = clear;
        clear.setAlpha(0);
        opaque.setAlphaF(fade);
        QLinearGradient gradient(0, H*.66, 0, H*.8);
        gradient.setColorAt(0, clear);
        gradient.setColorAt(1, opaque);
        p.fillRect(QRectF(0, H*.66, W, H*.34), gradient);
    }
    const auto scene = [&](int index, double time, double opacity) {
        if (index == 0 || index == lastStop || opacity <= 0 || time <= 0)
            return;
        p.save();
        p.setOpacity(opacity);
        p.translate(camera.map(stop(index).camera) - QPointF(0, H*.045 + camera.viewportCenter.y() - H/2));
        p.scale(z*camera.zoom/14, z*camera.zoom/14);
        paintScene(p, index, time);
        p.restore();
    };
    // The approved exit shows the outgoing illustration in its late phase.
    scene(from, 18 + t, 1 - ramp(u, 0, .22));
    scene(to, t - duration*.8, 1);
    const double height = mix(330*z, 240*z, finalWeight);
    if (to == lastStop && u >= 1)
        finish(p, camera, t - duration, width, height);
    else
        pen(p, "pluma", tip, height, to == lastStop ? 1 : 1 - ramp(u,.86,1));
    p.restore();
    return night;
}

void paintInstallerInk(QPainter& p, QSizeF size, QSizeF desktop, double progress) {
    const double W = size.width(), H = size.height();
    const Signature& sig = signature();
    const double width = std::min(760.0, W);
    const double start = sig.nearest({-250 - width/28 - 1, 66}) + 4;
    const Trace end = sig.at(mix(start, sig.installed(width), unit(progress)));
    const Camera camera{stop(0).camera, {W/2, H/2 + 26}, 14};
    const double z = sceneScale(desktop);
    const QPointF tip = drawSignature(p, size, camera, end, 8*z, QColor("#1D1D1F"));
    pen(p, "pluma", tip, 330*z);
}

} // namespace finily::welcome
