#include "engine/PdfKeeper.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QSet>
#include <QStandardPaths>
#include <QThreadPool>

#include <filesystem>

namespace finily {
namespace {

QString keeperRoot() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/pdfs/");
}

// Una carpeta por ruta original, con el nombre de siempre dentro: es el que se enseña como título.
QString keptFile(const QString& path) {
    const QFileInfo info(path);
    const QByteArray key = QCryptographicHash::hash(info.absoluteFilePath().toUtf8(), QCryptographicHash::Sha1);
    return keeperRoot() + QString::fromLatin1(key.toHex()) + QLatin1Char('/') + info.fileName();
}

std::filesystem::path native(const QString& path) {
    return std::filesystem::path(path.toStdU16String());
}

void keepNow(const QString& path, const QString& target) {
    const QFileInfo source(path), kept(target);
    if (!source.isFile() || source.size() == 0)
        return;
    std::error_code error;
    if (kept.exists()
        && (std::filesystem::equivalent(native(path), native(target), error)
            || (kept.size() == source.size() && kept.lastModified() >= source.lastModified())))
        return;
    if (!QDir().mkpath(kept.absolutePath()))
        return;
    // Primero aparte y luego en su sitio: si algo falla, lo que ya estaba guardado no se pierde.
    const QString pending = target + QStringLiteral(".nuevo");
    QFile::remove(pending);
    error.clear();
    std::filesystem::create_hard_link(native(path), native(pending), error);
    if (error && !QFile::copy(path, pending)) {
        QFile::remove(pending);
        return;
    }
    error.clear();
    std::filesystem::rename(native(pending), native(target), error);
    if (error)
        QFile::remove(pending);
}

QThreadPool& keeperPool() {
    static QThreadPool* pool = [] {
        auto* p = new QThreadPool;
        p->setMaxThreadCount(1);
        qAddPostRoutine(waitForKeptPdfs);
        return p;
    }();
    return *pool;
}

} // namespace

void keepPdf(const QString& path) {
    if (!path.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive) || path.startsWith(keeperRoot()))
        return;
#ifdef Q_OS_ANDROID // lo que se abre en la tableta ya es una copia propia
    if (path.startsWith(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)))
        return;
#endif
    const QString target = keptFile(path);
    {
        static QMutex mutex;
        static QSet<QString> done;
        const QMutexLocker locker(&mutex);
        if (done.contains(target))
            return;
        done.insert(target);
    }
    keeperPool().start([path, target] { keepNow(path, target); });
}

QString keptPdf(const QString& path) {
    if (path.isEmpty())
        return {};
    const QString target = keptFile(path);
    return QFileInfo::exists(target) ? target : QString();
}

void waitForKeptPdfs() {
    keeperPool().waitForDone();
}

} // namespace finily
