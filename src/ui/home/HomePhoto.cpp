#include "ui/home/HomePhoto.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QStandardPaths>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

namespace finily::homephoto {
namespace {

constexpr int kStored = 1000; // lado mayor de la copia
constexpr int kSoft = 420;    // lado mayor de la desenfocada: más no se notaría

struct Look {
    QImage soft;
    tokens::Palette palette;
};
struct Photo {
    QPixmap thumb;
    std::array<Look, 2> looks; // clara y oscura
};

int g_revision = 0;
bool g_shown = true; // la app arranca en Inicio
std::optional<Photo> g_photo;
bool g_loaded = false;

QString storedFile() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/inicio-fondo.jpg");
}

double luminance(const QColor& c) {
    const auto part = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * part(c.redF()) + 0.7152 * part(c.greenF()) + 0.0722 * part(c.blueF());
}

double contrast(const QColor& a, const QColor& b) {
    const double x = luminance(a), y = luminance(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

QColor tone(int hue, double saturation, double lightness) {
    return QColor(QColor::fromHslF(float(hue / 360.0), float(saturation), float(lightness)).rgb());
}

// Aclara o aclara menos hasta que se lea (4,5:1) sobre `under`.
QColor readable(int hue, double saturation, double lightness, const QColor& under, bool dark) {
    QColor c = tone(hue, saturation, lightness);
    while (contrast(c, under) < 4.5 && lightness > 0.06 && lightness < 0.94) {
        lightness += dark ? 0.02 : -0.02;
        c = tone(hue, saturation, lightness);
    }
    return c;
}

// Un pase de desenfoque por filas; girando la imagen sirve también para las columnas.
QImage blurRows(const QImage& in, int radius) {
    QImage out(in.size(), in.format());
    const int w = in.width(), n = 2 * radius + 1;
    for (int y = 0; y < in.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(in.constScanLine(y));
        QRgb* d = reinterpret_cast<QRgb*>(out.scanLine(y));
        int r = 0, g = 0, b = 0;
        const auto add = [&](int x, int sign) {
            const QRgb c = s[std::clamp(x, 0, w - 1)];
            r += sign * qRed(c);
            g += sign * qGreen(c);
            b += sign * qBlue(c);
        };
        for (int x = -radius; x <= radius; ++x)
            add(x, 1);
        for (int x = 0; x < w; ++x) {
            d[x] = qRgb(r / n, g / n, b / n);
            add(x + radius + 1, 1);
            add(x - radius, -1);
        }
    }
    return out;
}

// La propia imagen, más clara o más oscura pero con sus tonos: sin velo encima.
QImage soften(const QImage& photo, bool dark, QColor* hardest) {
    QImage img = photo.scaled(kSoft, kSoft, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                     .convertToFormat(QImage::Format_RGB32);
    for (int pass = 0; pass < 2; ++pass) {
        img = blurRows(img, 2);
        img = blurRows(img.transformed(QTransform().rotate(90)), 2).transformed(QTransform().rotate(-90));
    }
    // Se parte de un rango amplio y se estrecha si algún color (un amarillo, un azul) taparía las letras.
    const QColor ink = dark ? QColor(0xF2, 0xF2, 0xF2) : QColor(0x24, 0x24, 0x24);
    for (float range = dark ? 0.30f : 0.23f;; range *= 0.8f) {
        QImage out(img.size(), img.format());
        std::vector<QColor> seen;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb* from = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            QRgb* to = reinterpret_cast<QRgb*>(out.scanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                float h, s, l;
                QColor(from[x]).getHslF(&h, &s, &l);
                const QColor c = QColor::fromHslF(std::max(0.0f, h), s * (dark ? 0.62f : 0.72f),
                                                  dark ? 0.05f + range * l : 0.97f - range * (1.0f - l));
                to[x] = c.rgb();
                if ((x + y * 7) % 16 == 0)
                    seen.push_back(c);
            }
        }
        // El punto donde más cuesta leer, sin contar motas sueltas.
        const auto at = seen.begin() + std::ptrdiff_t(double(seen.size() - 1) * (dark ? 0.985 : 0.015));
        std::nth_element(seen.begin(), at, seen.end(), [](const QColor& a, const QColor& b) { return luminance(a) < luminance(b); });
        *hardest = *at;
        if (contrast(*at, ink) >= 8.0 || range < 0.05f)
            return out;
    }
}

struct Hues {
    int vivid = 0;  // el color más vivo: botones
    int common = 0; // el que más ocupa: tiñe apenas los fondos
    double strength = 0.0; // 0 en una foto gris
};

Hues readHues(const QImage& photo) {
    constexpr int kSide = 64, kSlots = 24;
    const QImage img = photo.scaled(kSide, kSide, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                           .convertToFormat(QImage::Format_RGB32);
    std::array<double, kSlots> vivid{}, common{};
    double total = 0.0;
    for (int y = 0; y < kSide; ++y) {
        for (int x = 0; x < kSide; ++x) {
            const QColor c(img.pixel(x, y));
            const double chroma = std::max({c.redF(), c.greenF(), c.blueF()}) - std::min({c.redF(), c.greenF(), c.blueF()});
            if (chroma < 0.04)
                continue;
            const size_t slot = size_t(std::max(0, c.hslHue()) * kSlots / 360) % kSlots;
            vivid[slot] += std::pow(chroma, 2.2);
            common[slot] += chroma;
            total += chroma;
        }
    }
    const auto top = [](const auto& a) {
        return int(std::max_element(a.begin(), a.end()) - a.begin()) * 360 / kSlots + 180 / kSlots;
    };
    return {top(vivid), top(common), std::min(1.0, total / (kSide * kSide) * 3.2)};
}

tokens::Palette tinted(const Hues& hues, bool dark, const QColor& hardest) {
    tokens::Palette p = tokens::paletteFor(dark);
    const double q = hues.strength * 0.5;
    const auto base = [&](double s, double l) { return tone(hues.common, q * s, l); };
    p.bg = dark ? base(0.45, 0.07) : base(0.6, 0.955);
    p.surface = dark ? base(0.4, 0.12) : base(0.5, 0.992);
    p.raised = dark ? base(0.4, 0.18) : base(0.5, 0.945);
    if (dark)
        p.knob = base(0.25, 0.31);
    p.text = dark ? base(0.3, 0.95) : base(0.35, 0.14);
    p.icon = dark ? base(0.3, 0.88) : base(0.35, 0.24);
    p.muted = readable(hues.common, q * 0.25, dark ? 0.69 : 0.37, hardest, dark);
    p.faint = p.muted;
    p.faint.setAlpha(150);
    p.accent = readable(hues.vivid, hues.strength < 0.08 ? 0.0 : 0.45 + hues.strength * 0.3, dark ? 0.62 : 0.5,
                        p.surface, dark);
    p.accentText = p.accent;
    const QColor white(Qt::white), ink(0x15, 0x15, 0x1A);
    p.accentFg = contrast(p.accent, white) >= 4.5 || contrast(p.accent, white) > contrast(p.accent, ink) ? white : ink;
    return p;
}

const std::optional<Photo>& photo() {
    if (std::exchange(g_loaded, true))
        return g_photo;
    const QImage image(storedFile());
    if (image.isNull())
        return g_photo;
    Photo made;
    const int side = std::min(image.width(), image.height());
    made.thumb = QPixmap::fromImage(image.copy((image.width() - side) / 2, (image.height() - side) / 2, side, side)
                                        .scaled(160, 160, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    const Hues hues = readHues(image);
    for (const bool dark : {false, true}) {
        QColor hardest;
        Look& look = made.looks[size_t(dark)];
        look.soft = soften(image, dark, &hardest);
        look.palette = tinted(hues, dark, hardest);
    }
    g_photo = std::move(made);
    return g_photo;
}

void changed() {
    g_photo.reset();
    g_loaded = false;
    ++g_revision;
}

} // namespace

bool exists() { return photo().has_value(); }

bool choose(const QString& file) {
    QImageReader reader(file);
    reader.setAutoTransform(true); // las fotos del celular vienen giradas
    if (const QSize size = reader.size(); size.width() > kStored * 2 || size.height() > kStored * 2)
        reader.setScaledSize(size.scaled(kStored * 2, kStored * 2, Qt::KeepAspectRatio));
    QImage image = reader.read();
    if (image.isNull())
        return false;
    if (std::max(image.width(), image.height()) > kStored)
        image = image.scaled(kStored, kStored, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QImage flat(image.size(), QImage::Format_RGB32); // un PNG con partes transparentes, sobre blanco
    flat.fill(Qt::white);
    QPainter(&flat).drawImage(0, 0, image);
    QDir().mkpath(QFileInfo(storedFile()).absolutePath());
    if (!flat.save(storedFile(), "JPG", 90))
        return false;
    changed();
    return true;
}

void remove() {
    QFile::remove(storedFile());
    changed();
}

int revision() { return g_revision; }
void setShown(bool shown) { g_shown = shown; }
bool active() { return g_shown && exists(); }

const QPixmap& thumbnail() {
    static const QPixmap none;
    return photo() ? photo()->thumb : none;
}

QPixmap backdrop(bool dark, const QSize& size, qreal dpr) {
    if (!photo() || size.isEmpty())
        return {};
    const QSize pixels = (QSizeF(size) * dpr).toSize();
    const QImage full = photo()->looks[size_t(dark)].soft.scaled(pixels, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    QPixmap out = QPixmap::fromImage(full.copy((full.width() - pixels.width()) / 2, (full.height() - pixels.height()) / 2,
                                               pixels.width(), pixels.height()));
    out.setDevicePixelRatio(dpr);
    return out;
}

tokens::Palette palette(bool dark) {
    return photo() ? photo()->looks[size_t(dark)].palette : tokens::paletteFor(dark);
}

} // namespace finily::homephoto
