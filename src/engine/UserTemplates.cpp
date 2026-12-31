#include "engine/UserTemplates.h"

#include <QBuffer>
#include <QCache>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QMutex>
#include <QPainter>
#include <QPdfDocument>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace finily {
namespace {

constexpr int kMaxSide = 2200; // nitidez de sobra para una hoja sin inflar el cuaderno

struct Entry {
    QImage image;
    QByteArray data;
};

// Las miniaturas y el guardado corren en otros hilos.
QMutex& mutex() {
    static QMutex m;
    return m;
}
QCache<int, Entry>& cache() {
    static QCache<int, Entry> c(64 * 1024); // 64 MB en KB
    return c;
}

int entryCostKb(const Entry& entry) {
    return std::max(1, int((entry.image.sizeInBytes() + entry.data.size()) / 1024));
}

QString directory() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/templates");
}

int idFor(const QByteArray& data) {
    const QByteArray hash = QCryptographicHash::hash(data, QCryptographicHash::Sha1);
    quint32 n = 0;
    for (int i = 0; i < 4; ++i)
        n = (n << 8) | quint8(hash.at(i));
    return kUserTemplateBase + int(n & 0x3FFFFFFF);
}

// Los archivos se llaman «<número>~<nombre>.<png|jpg>».
QFileInfoList libraryFiles() {
    return QDir(directory()).entryInfoList({QStringLiteral("*~*.png"), QStringLiteral("*~*.jpg")},
                                           QDir::Files, QDir::Time);
}

int idOf(const QFileInfo& file) {
    return file.fileName().section(QLatin1Char('~'), 0, 0).toInt();
}

QString fileFor(int id) {
    for (const QFileInfo& file : libraryFiles())
        if (idOf(file) == id)
            return file.absoluteFilePath();
    return {};
}

Entry entryFor(BackgroundTemplate tpl) {
    const int id = int(tpl);
    if (!isUserTemplate(tpl))
        return {};
    {
        QMutexLocker locker(&mutex());
        if (const Entry* hit = cache().object(id))
            return *hit;
    }
    QFile file(fileFor(id));
    if (file.fileName().isEmpty() || !file.open(QIODevice::ReadOnly))
        return {};
    registerUserTemplate(id, file.readAll());
    QMutexLocker locker(&mutex());
    if (const Entry* hit = cache().object(id))
        return *hit;
    return {};
}

QImage onWhite(const QImage& source) {
    QImage out(source.size(), QImage::Format_RGB32);
    out.fill(Qt::white);
    QPainter(&out).drawImage(out.rect(), source);
    return out;
}

QImage readSource(const QString& path) {
    if (path.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) {
        QPdfDocument pdf;
        if (pdf.load(path) != QPdfDocument::Error::None || pdf.pageCount() < 1)
            return {};
        const QSizeF points = pdf.pagePointSize(0);
        if (points.width() <= 0 || points.height() <= 0)
            return {};
        const QImage page = pdf.render(0, points.scaled(kMaxSide, kMaxSide, Qt::KeepAspectRatio).toSize());
        return page.isNull() ? QImage() : onWhite(page);
    }
    QImageReader reader(path);
    reader.setAutoTransform(true); // fotos del celular: respetar su giro
    const QSize size = reader.size();
    const bool vector = reader.format().startsWith("svg");
    if (size.isValid() && (vector || size.width() > kMaxSide || size.height() > kMaxSide))
        reader.setScaledSize(size.scaled(kMaxSide, kMaxSide, Qt::KeepAspectRatio));
    return reader.read();
}

QByteArray encode(const QImage& image, const char* format, int quality = -1) {
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    return image.save(&buffer, format, quality) ? data : QByteArray();
}

} // namespace

QVector<UserTemplate> userTemplates() {
    QVector<UserTemplate> out;
    for (const QFileInfo& file : libraryFiles())
        if (const int id = idOf(file); id >= kUserTemplateBase)
            out.append({BackgroundTemplate(id), file.completeBaseName().section(QLatin1Char('~'), 1)});
    return out;
}

QString userTemplateName(BackgroundTemplate tpl) {
    for (const UserTemplate& item : userTemplates())
        if (item.tpl == tpl)
            return item.name;
    return {};
}

std::optional<BackgroundTemplate> addUserTemplate(const QString& sourcePath) {
    const QImage image = readSource(sourcePath);
    if (image.isNull())
        return std::nullopt;
    const char* format = "PNG";
    QByteArray data = encode(image, format);
    // Una foto en PNG pesa varios megas y se copia en cada cuaderno: mejor JPEG.
    if (data.size() > 1500 * 1024 && !image.hasAlphaChannel()) {
        format = "JPG";
        data = encode(image, format, 90);
    }
    if (data.isEmpty() || !QDir().mkpath(directory()))
        return std::nullopt;
    const int id = idFor(data);
    QString name = QFileInfo(sourcePath).completeBaseName().remove(QLatin1Char('~')).trimmed().left(60);
    if (name.isEmpty())
        name = QStringLiteral("Mi plantilla");
    if (const QString old = fileFor(id); !old.isEmpty())
        QFile::remove(old); // la misma hoja otra vez: pasa al principio
    QSaveFile file(QStringLiteral("%1/%2~%3.%4")
                       .arg(directory(), QString::number(id), name, QString::fromLatin1(format).toLower()));
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        return std::nullopt;
    registerUserTemplate(id, data);
    return BackgroundTemplate(id);
}

bool removeUserTemplate(BackgroundTemplate tpl) {
    const QString path = fileFor(int(tpl));
    return !path.isEmpty() && QFile::remove(path);
}

QImage userTemplateImage(BackgroundTemplate tpl) {
    return entryFor(tpl).image;
}

QByteArray userTemplateData(BackgroundTemplate tpl) {
    return entryFor(tpl).data;
}

void registerUserTemplate(int id, const QByteArray& data) {
    if (id < kUserTemplateBase || data.isEmpty() || idFor(data) != id)
        return;
    {
        QMutexLocker locker(&mutex());
        if (cache().contains(id))
            return;
    }
    QBuffer buffer;
    buffer.setData(data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const QSize size = reader.size();
    if (size.width() > kMaxSide || size.height() > kMaxSide)
        return;
    const QImage image = reader.read().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (image.isNull())
        return;
    QMutexLocker locker(&mutex());
    auto* entry = new Entry{image, data};
    cache().insert(id, entry, entryCostKb(*entry));
}

} // namespace finily
