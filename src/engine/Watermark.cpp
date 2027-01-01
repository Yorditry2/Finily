#include "engine/Watermark.h"

#include "core/Utils.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFontMetricsF>
#include <QImage>
#include <QImageReader>
#include <QMutex>
#include <QPaintEngine>
#include <QPainter>
#include <QPainterPath>
#include <QStandardPaths>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <utility>

namespace finily {

namespace {

constexpr int kImageSide = 1000;

QMutex s_lock;
std::optional<Watermark> s_mark;

QString imagePath(qint64 stamp) {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/marca/%1.png").arg(stamp);
}

// Lo casi blanco se vuelve transparente poco a poco, para que los bordes no queden con dientes.
QImage withoutWhite(QImage image) {
    constexpr int kFade = 40;
    for (int y = 0; y < image.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const QRgb c = line[x];
            const int fade = 255 - std::min({qRed(c), qGreen(c), qBlue(c)});
            if (fade >= kFade)
                continue;
            const double a = double(fade) / kFade;
            const auto lift = [a](int v) { return a <= 0.0 ? 255 : std::clamp(int(std::lround((v - 255.0 * (1.0 - a)) / a)), 0, 255); };
            line[x] = qRgba(lift(qRed(c)), lift(qGreen(c)), lift(qBlue(c)), int(std::lround(qAlpha(c) * a)));
        }
    }
    return image;
}

struct LoadedImage {
    qint64 stamp = 0;
    bool dropWhite = false;
    bool hasWhite = false;
    QImage image;
};

LoadedImage loadedImage(const Watermark& mark) {
    static QMutex lock;
    static LoadedImage last;
    const QMutexLocker locker(&lock);
    if (last.stamp != mark.image || last.dropWhite != mark.dropWhite) {
        last = {mark.image, mark.dropWhite, false, QImage(imagePath(mark.image)).convertToFormat(QImage::Format_ARGB32)};
        if (!last.image.isNull()) {
            const auto white = [&](int x, int y) {
                const QRgb c = last.image.pixel(x, y);
                return qAlpha(c) > 250 && std::min({qRed(c), qGreen(c), qBlue(c)}) >= 240;
            };
            const int r = last.image.width() - 1, b = last.image.height() - 1;
            last.hasWhite = int(white(0, 0)) + int(white(r, 0)) + int(white(0, b)) + int(white(r, b)) >= 3;
            if (last.hasWhite && mark.dropWhite)
                last.image = withoutWhite(last.image);
        }
    }
    return last;
}

// En pantalla la imagen se achica una sola vez con buena calidad; en un PDF va entera.
QImage fittedImage(const QPainter& p, const QImage& image, const QSizeF& size) {
    const auto* engine = p.paintEngine();
    if (engine && (engine->type() == QPaintEngine::Pdf || engine->type() == QPaintEngine::Picture))
        return image;
    const QTransform t = p.deviceTransform();
    const double scale = std::hypot(t.m11(), t.m12());
    const QSize pixels = (size * scale).toSize().expandedTo({1, 1});
    if (pixels.width() >= image.width())
        return image;
    thread_local struct { qint64 key = 0; QSize size; QImage image; } last;
    if (last.key != image.cacheKey() || last.size != pixels)
        last = {image.cacheKey(), pixels, image.scaled(pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)};
    return last.image;
}

} // namespace

Watermark watermark() {
    const QMutexLocker lock(&s_lock);
    if (!s_mark) {
        const auto s = appSettings();
        const auto value = [&](const char* key, const QVariant& fallback) { return s->value(QStringLiteral("watermark/") + QLatin1String(key), fallback); };
        // Antes solo había esquina o toda la hoja, con tres fuerzas.
        const size_t strength = size_t(std::clamp(value("strength", 1).toInt(), 0, 2));
        Watermark m;
        m.on = value("on", false).toBool();
        m.text = value("text", QString()).toString();
        m.repeated = value("repeated", value("place", 0).toInt() == 1).toBool();
        m.x = std::clamp(value("x", 1.0).toDouble(), 0.0, 1.0);
        m.y = std::clamp(value("y", 1.0).toDouble(), 0.0, 1.0);
        m.size = std::clamp(value("size", 100).toInt(), Watermark::kMinSize, Watermark::kMaxSize);
        m.angle = value("angle", m.repeated ? Watermark::kRepeatedAngle : 0).toInt() % 360;
        m.opacity = std::clamp(value("opacity", (m.repeated ? std::array{5, 9, 16} : std::array{28, 45, 75})[strength]).toInt(),
                               Watermark::kMinOpacity, 100);
        m.font = std::max(0, value("font", 0).toInt());
        m.color = QColor(value("color", QString()).toString());
        m.useImage = value("useImage", false).toBool();
        m.image = value("image", 0).toLongLong();
        m.dropWhite = value("dropWhite", true).toBool();
        if (m.image && !QFile::exists(imagePath(m.image)))
            m.image = 0;
        s_mark = m;
    }
    return *s_mark;
}

void setWatermark(const Watermark& mark, bool store) {
    const QMutexLocker lock(&s_lock);
    s_mark = mark;
    if (!store)
        return;
    const auto s = appSettings();
    const auto save = [&](const char* key, const QVariant& v) { s->setValue(QStringLiteral("watermark/") + QLatin1String(key), v); };
    save("on", mark.on);
    save("text", mark.text);
    save("repeated", mark.repeated);
    save("x", mark.x);
    save("y", mark.y);
    save("size", mark.size);
    save("angle", mark.angle);
    save("opacity", mark.opacity);
    save("font", mark.font);
    save("color", mark.color.isValid() ? mark.color.name() : QString());
    save("useImage", mark.useImage);
    save("image", mark.image);
    save("dropWhite", mark.dropWhite);
}

bool setWatermarkImage(const QString& path) {
    QImageReader reader(path);
    reader.setAutoTransform(true);
    if (reader.format().startsWith("svg") && reader.size().isValid())
        reader.setScaledSize(reader.size().scaled(kImageSide, kImageSide, Qt::KeepAspectRatio));
    QImage image = reader.read();
    if (image.isNull())
        return false;
    if (std::max(image.width(), image.height()) > kImageSide)
        image = image.scaled(kImageSide, kImageSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    Watermark mark = watermark();
    const qint64 before = mark.image;
    mark.image = std::max(before + 1, QDateTime::currentMSecsSinceEpoch()); // otro nombre: nadie se queda con la de antes
    const QString to = imagePath(mark.image);
    if (!QDir().mkpath(QFileInfo(to).absolutePath()) || !image.save(to, "PNG"))
        return false;
    mark.useImage = true;
    setWatermark(mark);
    if (before)
        QFile::remove(imagePath(before));
    return true;
}

void removeWatermarkImage() {
    Watermark mark = watermark();
    QFile::remove(imagePath(std::exchange(mark.image, 0)));
    setWatermark(mark);
}

QImage watermarkImage(const Watermark& mark) { return mark.image ? loadedImage(mark).image : QImage(); }

bool watermarkImageHasWhite(const Watermark& mark) { return mark.image && loadedImage(mark).hasWhite; }

namespace {

struct Art {
    QImage image;
    QPainterPath path; // centrada en el origen
    QSizeF size;
    int applied = 0;
};

double sideOf(const QRectF& area) { return std::sqrt(area.width() * area.height()); }

// Lo que ocupa ya girada.
QSizeF turned(const QSizeF& size, int angle) {
    const double a = angle * std::numbers::pi / 180.0, c = std::abs(std::cos(a)), s = std::abs(std::sin(a));
    return {size.width() * c + size.height() * s, size.width() * s + size.height() * c};
}

// El sitio por donde se puede mover el centro sin que se salga de la hoja.
QRectF travel(const QRectF& area, const QSizeF& size, int angle) {
    const double gap = sideOf(area) * 0.022;
    const QSizeF box = turned(size, angle);
    const double w = std::max(0.0, area.width() - 2.0 * gap - box.width()), h = std::max(0.0, area.height() - 2.0 * gap - box.height());
    return {area.center().x() - w / 2.0, area.center().y() - h / 2.0, w, h};
}

Art makeArt(const QRectF& area, const Watermark& mark) {
    Art art;
    const double side = sideOf(area);
    if (side <= 0.0)
        return art;
    double scale = 1.0;
    QPainterPath path;
    if (mark.useImage) {
        art.image = watermarkImage(mark);
        if (art.image.isNull())
            return art;
        art.size = QSizeF(art.image.size()).scaled(QSizeF(side * 0.22, side * 0.085), Qt::KeepAspectRatio);
    } else {
        // A tamaño fijo y luego a escala: en un PDF, las letras de menos de un punto saldrían deformes.
        constexpr double kSize = 40.0, kTall = kSize * 0.74;
        const QString text = mark.text.trimmed();
        QFont font = textFont(kSize, mark.font);
        if (mark.font == 0)
            font.setWeight(QFont::DemiBold);
        const double wide = std::max(1.0, QFontMetricsF(font).horizontalAdvance(text));
        path.setFillRule(Qt::WindingFill); // la letra tiene trazos que se pisan: si no, quedan huecos
        path.addText(-wide / 2.0, kTall / 2.0, font, text);
        scale = side * 0.028 / kSize;
        art.size = QSizeF(wide, kTall) * scale;
    }
    const double gap = side * 0.022;
    const QSizeF box = turned(art.size, mark.angle);
    const double most = std::min((area.width() - 2.0 * gap) / box.width(), (area.height() - 2.0 * gap) / box.height());
    const double grow = std::min(mark.size / 100.0, most);
    art.applied = int(std::floor(grow * 100.0));
    art.size *= grow;
    art.path = QTransform::fromScale(scale * grow, scale * grow).map(path);
    return art;
}

QPointF spotOf(const QRectF& area, const Watermark& mark, const QSizeF& size) {
    if (mark.repeated)
        return area.center();
    const QRectF room = travel(area, size, mark.angle);
    return {room.left() + mark.x * room.width(), room.top() + mark.y * room.height()};
}

} // namespace

WatermarkSpot watermarkSpot(const QRectF& area, const Watermark& mark) {
    const Art art = makeArt(area, mark);
    return {spotOf(area, mark, art.size), art.size, art.applied};
}

void moveWatermark(Watermark& mark, const QRectF& area, const QPointF& center) {
    const QRectF room = travel(area, makeArt(area, mark).size, mark.angle);
    mark.x = room.width() > 0.0 ? std::clamp((center.x() - room.left()) / room.width(), 0.0, 1.0) : 0.5;
    mark.y = room.height() > 0.0 ? std::clamp((center.y() - room.top()) / room.height(), 0.0, 1.0) : 0.5;
}

void drawWatermark(QPainter& p, const QRectF& area, bool darkPaper, const Watermark& mark) {
    if (!mark.isVisible() || area.isEmpty())
        return;
    Art art = makeArt(area, mark);
    if (art.size.isEmpty())
        return;
    double alpha = mark.opacity / 100.0;
    if (darkPaper) // lo claro sobre oscuro se nota menos: con la misma fuerza se perdería
        alpha *= 1.0 + 0.5 * (1.0 - alpha);
    QColor ink = !mark.color.isValid() ? (darkPaper ? QColor(Qt::white) : QColor(20, 20, 24))
                                       : darkPaper ? mark.color.lighter(150) : mark.color;
    ink.setAlphaF(float(alpha));

    p.save();
    p.setClipRect(area, Qt::IntersectClip);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    if (!art.image.isNull()) {
        art.image = fittedImage(p, art.image, art.size);
        p.setOpacity(p.opacity() * alpha);
    }
    p.translate(spotOf(area, mark, art.size));
    p.rotate(mark.angle);
    const auto stamp = [&](const QPointF& center) {
        if (!art.image.isNull()) {
            p.drawImage(QRectF(center - QPointF(art.size.width(), art.size.height()) / 2.0, art.size), art.image);
            return;
        }
        p.save();
        p.translate(center);
        p.fillPath(art.path, ink);
        p.restore();
    };
    if (mark.repeated) {
        const double side = sideOf(area);
        const double stepX = art.size.width() + side * 0.16, stepY = std::max(side * 0.16, art.size.height() * 2.2);
        const double reach = std::hypot(area.width(), area.height()) / 2.0;
        const int rows = int(std::ceil(reach / stepY)), columns = int(std::ceil(reach / stepX)) + 1;
        for (int row = -rows; row <= rows; ++row)
            for (int column = -columns; column <= columns; ++column)
                stamp({(column + (row % 2 ? 0.5 : 0.0)) * stepX, row * stepY});
    } else {
        stamp({});
    }
    p.restore();
}

} // namespace finily
