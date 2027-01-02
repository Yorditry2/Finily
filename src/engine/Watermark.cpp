#include "engine/Watermark.h"

#include "core/Utils.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFontMetricsF>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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

namespace finily {

namespace {

constexpr int kImageSide = 1000;

QMutex s_lock;

struct Saved {
    bool on = false;
    QVector<Watermark> marks;
    int current = 0;
    std::array<bool, 3> shown = {true, true, true}; // por WatermarkPlace
};
std::optional<Saved> s_saved;
constexpr std::array<const char*, 3> kShownKeys = {"watermark/onSheet", "watermark/onAudience", "watermark/onExport"};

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
    // Dos: la hoja del profesor y la ventana de alumnos la piden a la vez, cada una a su tamaño.
    struct Fitted { qint64 key = 0; QSize size; QImage image; };
    thread_local std::array<Fitted, 2> last;
    if (last[0].key != image.cacheKey() || last[0].size != pixels)
        std::swap(last[0], last[1]);
    if (last[0].key != image.cacheKey() || last[0].size != pixels)
        last[0] = {image.cacheKey(), pixels, image.scaled(pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)};
    return last[0].image;
}

QJsonObject toJson(const Watermark& m) {
    return {{"text", m.text}, {"repeated", m.repeated}, {"x", m.x}, {"y", m.y}, {"size", m.size}, {"angle", m.angle},
            {"opacity", m.opacity}, {"font", m.font}, {"color", m.color.isValid() ? m.color.name() : QString()},
            {"useImage", m.useImage}, {"image", m.image}, {"dropWhite", m.dropWhite}};
}

Watermark fromJson(const QJsonObject& o) {
    Watermark m;
    m.text = o["text"].toString();
    m.repeated = o["repeated"].toBool();
    m.x = std::clamp(o["x"].toDouble(1.0), 0.0, 1.0);
    m.y = std::clamp(o["y"].toDouble(1.0), 0.0, 1.0);
    m.size = std::clamp(o["size"].toInt(100), Watermark::kMinSize, Watermark::kMaxSize);
    m.angle = o["angle"].toInt() % 360;
    m.opacity = std::clamp(o["opacity"].toInt(Watermark::kOpacity), Watermark::kMinOpacity, 100);
    m.font = std::max(0, o["font"].toInt());
    m.color = QColor(o["color"].toString());
    m.useImage = o["useImage"].toBool();
    m.image = o["image"].toInteger();
    m.dropWhite = o["dropWhite"].toBool(true);
    if (m.image && !QFile::exists(imagePath(m.image)))
        m.image = 0;
    return m;
}

// Hasta la 0.7.0 había una sola, con su texto y su imagen a la vez: cada cosa pasa a ser una marca.
void readSingle(Saved& saved, QSettings& s) {
    QJsonObject o;
    for (const char* key : {"text", "color"})
        o[QLatin1String(key)] = s.value(QStringLiteral("watermark/") + QLatin1String(key)).toString();
    for (const char* key : {"x", "y", "size", "angle", "opacity", "font", "image"})
        if (const QVariant v = s.value(QStringLiteral("watermark/") + QLatin1String(key)); v.isValid())
            o[QLatin1String(key)] = v.toDouble();
    // Y antes de eso, solo esquina o toda la hoja, con tres fuerzas.
    const bool repeated = s.value(QStringLiteral("watermark/repeated"), s.value(QStringLiteral("watermark/place"), 0).toInt() == 1).toBool();
    const size_t strength = size_t(std::clamp(s.value(QStringLiteral("watermark/strength"), 1).toInt(), 0, 2));
    o["repeated"] = repeated;
    if (!o.contains("angle"))
        o["angle"] = repeated ? Watermark::kRepeatedAngle : 0;
    if (!o.contains("opacity"))
        o["opacity"] = (repeated ? std::array{5, 9, 16} : std::array{28, 45, 75})[strength];
    o["dropWhite"] = s.value(QStringLiteral("watermark/dropWhite"), true).toBool();
    const bool usesImage = s.value(QStringLiteral("watermark/useImage"), false).toBool();
    for (const bool image : {usesImage, !usesImage}) { // primero, la que estaba puesta
        Watermark m = fromJson(o);
        m.useImage = image;
        if (image)
            m.text.clear();
        else
            m.image = 0;
        if (!m.isEmpty())
            saved.marks.append(m);
    }
}

// Las imágenes de marcas eliminadas se borran al volver a abrir: mientras tanto se puede deshacer.
void dropUnusedImages(const Saved& saved) {
    const QDir dir(QFileInfo(imagePath(0)).absolutePath());
    for (const QFileInfo& file : dir.entryInfoList({QStringLiteral("*.png")}, QDir::Files))
        if (std::none_of(saved.marks.cbegin(), saved.marks.cend(), [&](const Watermark& m) { return m.image && QString::number(m.image) == file.baseName(); }))
            QFile::remove(file.filePath());
}

Saved& saved() { // con s_lock puesto
    if (s_saved)
        return *s_saved;
    Saved& out = s_saved.emplace();
    const auto s = appSettings();
    out.on = s->value(QStringLiteral("watermark/on"), false).toBool();
    for (size_t i = 0; i < kShownKeys.size(); ++i)
        out.shown[i] = s->value(QLatin1String(kShownKeys[i]), true).toBool();
    const QString list = s->value(QStringLiteral("watermark/saved")).toString();
    if (list.isEmpty()) {
        readSingle(out, *s);
        return out;
    }
    const QJsonDocument json = QJsonDocument::fromJson(list.toUtf8());
    for (const QJsonValue& v : json.array())
        if (const Watermark m = fromJson(v.toObject()); !m.isEmpty())
            out.marks.append(m);
    out.current = std::clamp(s->value(QStringLiteral("watermark/current"), 0).toInt(), 0, std::max(0, int(out.marks.size()) - 1));
    if (json.isArray())
        dropUnusedImages(out);
    return out;
}

void store() {
    const Saved& now = saved();
    QJsonArray list;
    for (const Watermark& m : now.marks)
        list.append(toJson(m));
    const auto s = appSettings();
    s->setValue(QStringLiteral("watermark/on"), now.on);
    s->setValue(QStringLiteral("watermark/saved"), QString::fromUtf8(QJsonDocument(list).toJson(QJsonDocument::Compact)));
    s->setValue(QStringLiteral("watermark/current"), now.current);
}

} // namespace

Watermark watermark() {
    const QMutexLocker lock(&s_lock);
    const Saved& now = saved();
    Watermark mark = now.marks.value(now.current);
    mark.on = now.on;
    return mark;
}

Watermark watermark(WatermarkPlace place) {
    Watermark mark = watermark();
    mark.on = mark.on && watermarkShown(place);
    return mark;
}

bool watermarkShown(WatermarkPlace place) {
    const QMutexLocker lock(&s_lock);
    return saved().shown[size_t(place)];
}

void setWatermarkShown(WatermarkPlace place, bool shown) {
    const QMutexLocker lock(&s_lock);
    saved().shown[size_t(place)] = shown;
    appSettings()->setValue(QLatin1String(kShownKeys[size_t(place)]), shown);
}

void setWatermark(const Watermark& mark, bool keep) {
    const QMutexLocker lock(&s_lock);
    Saved& now = saved();
    now.on = mark.on;
    if (!now.marks.isEmpty())
        now.marks[now.current] = mark;
    else if (!mark.isEmpty())
        now.marks.append(mark);
    if (keep)
        store();
}

QVector<Watermark> savedWatermarks() {
    const QMutexLocker lock(&s_lock);
    return saved().marks;
}

int currentWatermark() {
    const QMutexLocker lock(&s_lock);
    return saved().marks.isEmpty() ? -1 : saved().current;
}

void chooseWatermark(int index) {
    const QMutexLocker lock(&s_lock);
    if (index < 0 || index >= saved().marks.size())
        return;
    saved().current = index;
    store();
}

void insertWatermark(int index, const Watermark& mark) {
    const QMutexLocker lock(&s_lock);
    Saved& now = saved();
    now.current = std::clamp(index, 0, int(now.marks.size()));
    now.marks.insert(now.current, mark);
    store();
}

void removeWatermark(int index) {
    const QMutexLocker lock(&s_lock);
    Saved& now = saved();
    if (index < 0 || index >= now.marks.size())
        return;
    now.marks.removeAt(index);
    if (now.current >= index)
        now.current = std::max(0, now.current - 1);
    store();
}

qint64 storeWatermarkImage(const QString& path) {
    QImageReader reader(path);
    reader.setAutoTransform(true);
    if (reader.format().startsWith("svg") && reader.size().isValid())
        reader.setScaledSize(reader.size().scaled(kImageSide, kImageSide, Qt::KeepAspectRatio));
    QImage image = reader.read();
    if (image.isNull())
        return 0;
    if (std::max(image.width(), image.height()) > kImageSide)
        image = image.scaled(kImageSide, kImageSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    qint64 stamp = QDateTime::currentMSecsSinceEpoch();
    while (QFile::exists(imagePath(stamp)))
        ++stamp;
    const QString to = imagePath(stamp);
    return QDir().mkpath(QFileInfo(to).absolutePath()) && image.save(to, "PNG") ? stamp : 0;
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
