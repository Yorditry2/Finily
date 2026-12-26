#include "ui/editor/MediaPacks.h"

#include "core/Utils.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QVariantMap>

namespace finily {

namespace {

constexpr int kStickerSide = 512; // como los de WhatsApp

const QStringList& imageFilters() {
    static const QStringList kFilters = {QStringLiteral("*.webp"), QStringLiteral("*.gif"), QStringLiteral("*.png"),
                                         QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"), QStringLiteral("*.bmp"),
                                         QStringLiteral("*.svg")};
    return kFilters;
}

bool isImage(const QString& path) {
    return QDir::match(imageFilters(), QFileInfo(path).fileName());
}

QStringList imagesIn(const QString& folder) {
    QStringList out;
    const QDir dir(folder);
    for (const QString& f : dir.entryList(imageFilters(), QDir::Files, QDir::Name))
        out.append(dir.filePath(f));
    return out;
}

// Los paquetes de WhatsApp (.wastickers, .enc) son archivos ZIP.
bool unzip(const QString& src, const QString& folder) {
#ifdef Q_OS_WIN
    const QVector<QPair<QString, QStringList>> extractors = {
        {QStringLiteral("tar"), {QStringLiteral("-xf"), src, QStringLiteral("-C"), folder}},
    };
#else
    // El tar de GNU no abre ZIP: primero unzip y luego bsdtar.
    const QVector<QPair<QString, QStringList>> extractors = {
        {QStringLiteral("unzip"), {QStringLiteral("-o"), QStringLiteral("-q"), src, QStringLiteral("-d"), folder}},
        {QStringLiteral("bsdtar"), {QStringLiteral("-xf"), src, QStringLiteral("-C"), folder}},
        {QStringLiteral("tar"), {QStringLiteral("-xf"), src, QStringLiteral("-C"), folder}},
    };
#endif
    for (const auto& [program, args] : extractors) {
        QProcess proc;
#ifdef Q_OS_WIN
        proc.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* cpArgs) {
            cpArgs->flags |= 0x08000000; // CREATE_NO_WINDOW
        });
#endif
        proc.start(program, args);
        if (proc.waitForStarted(5000) && proc.waitForFinished(30000)
            && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0)
            return true;
    }
    return false;
}

QString freePath(const QDir& dir, const QString& base, const QString& suffix) {
    QString path = dir.filePath(base + QLatin1Char('.') + suffix);
    for (int i = 2; QFile::exists(path); ++i)
        path = dir.filePath(QStringLiteral("%1 %2.%3").arg(base).arg(i).arg(suffix));
    return path;
}

// Una foto grande se guarda como sticker de 512; lo que se mueve o ya es pequeño se copia igual.
bool addImage(PackKind kind, const QString& src, const QDir& dir) {
    const QFileInfo info(src);
    QImageReader reader(src);
    if (!reader.canRead())
        return false;
    if (kind == PackKind::Stickers && reader.imageCount() <= 1) {
        const QSize size = reader.size();
        const QString suffix = info.suffix().toLower();
        const bool vector = suffix == QLatin1String("svg");
        if (vector || suffix == QLatin1String("bmp") || std::max(size.width(), size.height()) > kStickerSide) {
            reader.setAutoTransform(true);
            reader.setScaledSize(size.scaled(kStickerSide, kStickerSide, Qt::KeepAspectRatio));
            const QImage image = reader.read();
            return !image.isNull() && image.save(freePath(dir, info.completeBaseName(), QStringLiteral("png")));
        }
    }
    return QFile::copy(src, freePath(dir, info.completeBaseName(), info.suffix()));
}

// Al cambiar de nombre un paquete, sus stickers siguen en Favoritos y Frecuentes.
void followRename(const QString& from, const QString& to) {
    const auto moved = [&](const QString& path) { return path.startsWith(from) ? to + path.mid(from.size()) : path; };
    for (const QString& key : {QStringLiteral("stickers/favorites"), QStringLiteral("stickers/recents")}) {
        QStringList paths = readAppSetting(key).toStringList();
        for (QString& path : paths)
            path = moved(path);
        writeAppSetting(key, paths);
    }
    const QString countKey = QStringLiteral("stickers/recentsCount");
    QVariantMap counts;
    const QVariantMap before = readAppSetting(countKey).toMap();
    for (auto it = before.cbegin(); it != before.cend(); ++it)
        counts.insert(moved(it.key()), it.value());
    writeAppSetting(countKey, counts);
}

} // namespace

QString packsRoot(PackKind kind) {
    const QString root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        + (kind == PackKind::Stickers ? QStringLiteral("/sticker-packs") : QStringLiteral("/image-sections"));
    QDir().mkpath(root);
    return root;
}

QVector<MediaPack> loadMediaPacks(PackKind kind) {
    QVector<MediaPack> packs;
    const QDir root(packsRoot(kind));
    for (const QString& name : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase | QDir::LocaleAware))
        packs.append({name, imagesIn(root.filePath(name))});
    return packs;
}

bool mediaPackExists(PackKind kind, const QString& name) {
    const QStringList names = QDir(packsRoot(kind)).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    return names.contains(name, Qt::CaseInsensitive); // en Windows «Historia» y «historia» son la misma carpeta
}

QString cleanPackName(const QString& text) {
    static const QRegularExpression kBad(QStringLiteral(R"([<>:"/\\|?*\x00-\x1f])"));
    static const QRegularExpression kDots(QStringLiteral(R"(^\.+|[. ]+$)"));
    QString name = text;
    return name.remove(kBad).simplified().left(40).remove(kDots);
}

bool saveMediaPack(PackKind kind, const QString& before, const QString& name, const QStringList& files) {
    if (name.isEmpty())
        return false;
    const QDir root(packsRoot(kind));
    const QString folder = root.filePath(name), old = root.filePath(before);
    QStringList wanted = files;
    if (!before.isEmpty() && before != name) {
        if (!QDir().rename(old, folder))
            return false;
        for (QString& path : wanted)
            if (path.startsWith(old + QLatin1Char('/')))
                path = folder + path.mid(old.size());
        if (kind == PackKind::Stickers)
            followRename(old + QLatin1Char('/'), folder + QLatin1Char('/'));
    }
    if (!QDir().mkpath(folder))
        return false;
    for (const QString& path : imagesIn(folder))
        if (!wanted.contains(path))
            removePackFile(path);
    bool ok = true;
    for (const QString& path : std::as_const(wanted))
        if (!path.startsWith(folder + QLatin1Char('/')))
            ok = addImage(kind, path, QDir(folder)) && ok;
    return ok;
}

void removeMediaPack(PackKind kind, const QString& name) {
    const QString folder = packsRoot(kind) + QLatin1Char('/') + name;
    if (!name.isEmpty() && !QFile::moveToTrash(folder))
        QDir(folder).removeRecursively();
}

void removePackFile(const QString& path) {
    if (!QFile::moveToTrash(path))
        QFile::remove(path);
}

QStringList askPackFiles(QWidget* parent, PackKind kind) {
    const QString images = QStringLiteral("*.png *.jpg *.jpeg *.webp *.gif *.bmp *.svg");
    const bool stickers = kind == PackKind::Stickers;
    return QFileDialog::getOpenFileNames(
        parent, QStringLiteral("Elegir imágenes"),
        QStandardPaths::writableLocation(stickers ? QStandardPaths::DownloadLocation : QStandardPaths::PicturesLocation),
        stickers ? QStringLiteral("Imágenes y paquetes de WhatsApp (%1 *.wastickers *.enc *.zip)").arg(images)
                 : QStringLiteral("Imágenes (%1)").arg(images));
}

QStringList packImages(const QStringList& picked, const QTemporaryDir& unpacked, QString* name) {
    QStringList out;
    for (const QString& src : picked) {
        if (isImage(src)) {
            out.append(src);
            continue;
        }
        const QFileInfo info(src);
        if (!QDir::match(QStringLiteral("*.wastickers;*.enc;*.zip"), info.fileName()))
            continue;
        const QString folder = unpacked.filePath(QString::number(QDir(unpacked.path()).count()));
        if (!QDir().mkpath(folder) || !unzip(src, folder))
            continue;
        QDirIterator it(folder, imageFilters(), QDir::Files, QDirIterator::Subdirectories);
        QStringList found;
        while (it.hasNext())
            found.append(it.next());
        found.sort();
        out += found;
        if (name && name->isEmpty() && !info.completeBaseName().startsWith(QLatin1String("STK_PK-")))
            *name = cleanPackName(info.completeBaseName());
    }
    return out;
}

} // namespace finily
