#include "engine/StoreContent.h"

#include "engine/StoreCatalog.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <optional>

namespace finily {
namespace {

constexpr int kMaxPieces = 200, kMaxSide = 6000;
constexpr QSize kCoverStored(630, 891);
constexpr int kPointerStored = 128, kFirstPointer = 100;
constexpr QLatin1String kCoverPrefix("t-");

QString contentDir() { return StoreCatalog::storeDir() + QStringLiteral("/contenido"); }
QString coversDir() { return StoreCatalog::storeDir() + QStringLiteral("/portadas"); }
QString contentFile(const QString& packId) { return contentDir() + QLatin1Char('/') + packId + QStringLiteral(".json"); }

QString cleanName(const QJsonObject& o) { return o.value(QLatin1String("name")).toString().simplified().left(24); }

QJsonArray piecesIn(const QByteArray& bytes, const char* key) {
    const QJsonArray pieces = QJsonDocument::fromJson(bytes).object().value(QLatin1String(key)).toArray();
    return pieces.size() <= kMaxPieces ? pieces : QJsonArray();
}

std::optional<QVector<StorePalette>> parsePalettes(const QByteArray& bytes) {
    QVector<StorePalette> out;
    for (const QJsonValue& value : piecesIn(bytes, "palettes")) {
        const QJsonObject o = value.toObject();
        StorePalette palette{cleanName(o), {}, StorePalette::LightPaper};
        const QString use = o.value(QLatin1String("for")).toString();
        if (use == QLatin1String("dark"))
            palette.use = StorePalette::DarkPaper;
        else if (use == QLatin1String("highlighter"))
            palette.use = StorePalette::Highlighter;
        for (const QJsonValue& c : o.value(QLatin1String("colors")).toArray())
            palette.colors.append(QColor(c.toString()));
        if (palette.name.isEmpty() || palette.colors.size() != 5
            || !std::all_of(palette.colors.cbegin(), palette.colors.cend(), [](const QColor& c) { return c.isValid(); }))
            return std::nullopt;
        out.append(palette);
    }
    return out.isEmpty() ? std::nullopt : std::optional(out);
}

QByteArray imageBytes(const QJsonObject& o) {
    return QByteArray::fromBase64(o.value(QLatin1String("image")).toString().toLatin1());
}

QImage readImage(const QByteArray& bytes, const QSize& most) {
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const QByteArray format = reader.format();
    const QSize size = reader.size();
    if ((format != "png" && format != "jpeg" && format != "jpg" && format != "webp") || size.isEmpty()
        || std::max(size.width(), size.height()) > kMaxSide)
        return {};
    const QImage image = reader.read();
    return image.width() > most.width() || image.height() > most.height()
        ? image.scaled(most, Qt::KeepAspectRatio, Qt::SmoothTransformation) : image;
}

bool write(const QString& path, const QByteArray& bytes) {
    QDir().mkpath(QFileInfo(path).path());
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

bool installCovers(const QString& packId, const QByteArray& bytes) {
    QJsonArray index;
    QVector<QPair<QString, QImage>> images;
    for (const QJsonValue& value : piecesIn(bytes, "covers")) {
        const QJsonObject o = value.toObject();
        const QByteArray data = imageBytes(o);
        const QImage image = readImage(data, kCoverStored);
        if (cleanName(o).isEmpty() || image.isNull())
            return false;
        const QString id = kCoverPrefix
            + QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex().left(16));
        images.append({id, image});
        index.append(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("name"), cleanName(o)}});
    }
    QDir().mkpath(coversDir());
    for (const auto& [id, image] : std::as_const(images))
        if (!image.save(coversDir() + QLatin1Char('/') + id + QStringLiteral(".png")))
            return false;
    return !index.isEmpty()
        && write(contentFile(packId), QJsonDocument(QJsonObject{{QStringLiteral("covers"), index}}).toJson(QJsonDocument::Compact));
}

bool installPointers(const QString& packId, const QByteArray& bytes) {
    QVector<QImage> images;
    for (const QJsonValue& value : piecesIn(bytes, "pointers")) {
        const QJsonObject o = value.toObject();
        const QJsonArray tip = o.value(QLatin1String("tip")).toArray();
        QImage image = readImage(imageBytes(o), {kPointerStored, kPointerStored}).convertToFormat(QImage::Format_ARGB32);
        if (cleanName(o).isEmpty() || image.isNull() || tip.size() != 2)
            return false;
        image.setText(QStringLiteral("name"), cleanName(o));
        image.setText(QStringLiteral("tipX"), QString::number(std::clamp(tip.at(0).toDouble(), 0.0, 1.0)));
        image.setText(QStringLiteral("tipY"), QString::number(std::clamp(tip.at(1).toDouble(), 0.0, 1.0)));
        image.setText(QStringLiteral("pack"), packId);
        images.append(image);
    }
    if (images.isEmpty())
        return false;
    removeStoreContent(StorePackKind::Pointers, packId); // una versión nueva sustituye a la anterior
    QDir().mkpath(pointersDir());
    int next = kFirstPointer;
    for (const QFileInfo& file : QDir(pointersDir()).entryInfoList({QStringLiteral("*.png")}, QDir::Files))
        next = std::max(next, file.completeBaseName().toInt() + 1);
    for (const QImage& image : std::as_const(images))
        if (!image.save(QStringLiteral("%1/%2.png").arg(pointersDir()).arg(next++), "PNG"))
            return false;
    return true;
}

QList<QByteArray> installedOf(StorePackKind kind) {
    QList<QByteArray> out;
    for (const InstalledStorePack& pack : StoreCatalog::loadInstalledPacks()) {
        QFile file(contentFile(pack.id));
        if (pack.kind == kind && file.open(QIODevice::ReadOnly))
            out.append(file.readAll());
    }
    return out;
}

} // namespace

QString pointersDir() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/pointers"); }

QVector<StorePalette> storePalettes() {
    QVector<StorePalette> out;
    for (const QByteArray& bytes : installedOf(StorePackKind::Palettes))
        out += parsePalettes(bytes).value_or(QVector<StorePalette>());
    return out;
}

QVector<StoreCover> storeCovers() {
    QVector<StoreCover> out;
    for (const QByteArray& bytes : installedOf(StorePackKind::Covers))
        for (const QJsonValue& value : piecesIn(bytes, "covers")) {
            const QJsonObject o = value.toObject();
            out.append({o.value(QLatin1String("id")).toString(), cleanName(o)});
        }
    return out;
}

bool isStoreCover(const QString& designId) { return designId.startsWith(kCoverPrefix); }

QImage storeCoverImage(const QString& designId) {
    static QHash<QString, QImage> seen;
    if (!isStoreCover(designId) || !isSafeStorePackId(designId))
        return {};
    if (const auto it = seen.constFind(designId); it != seen.constEnd())
        return *it;
    const QImage image(coversDir() + QLatin1Char('/') + designId + QStringLiteral(".png"));
    if (image.isNull()) // quizá se descargue después
        return {};
    if (seen.size() >= 24)
        seen.clear();
    return *seen.insert(designId, image);
}

bool installStoreContent(StorePackKind kind, const QString& packId, const QByteArray& bytes) {
    if (!isSafeStorePackId(packId))
        return false;
    switch (kind) {
    case StorePackKind::Palettes: return parsePalettes(bytes) && write(contentFile(packId), bytes);
    case StorePackKind::Covers: return installCovers(packId, bytes);
    case StorePackKind::Pointers: return installPointers(packId, bytes);
    default: return false;
    }
}

void removeStoreContent(StorePackKind kind, const QString& packId) {
    if (!isSafeStorePackId(packId))
        return;
    QFile::remove(contentFile(packId));
    if (kind != StorePackKind::Pointers)
        return;
    for (const QFileInfo& file : QDir(pointersDir()).entryInfoList({QStringLiteral("*.png")}, QDir::Files))
        if (QImageReader(file.filePath()).text(QStringLiteral("pack")) == packId)
            QFile::remove(file.filePath());
}

} // namespace finily
