#include "ui/FileDialogs.h"

#include <QFileDialog>

#ifdef Q_OS_ANDROID
#include "engine/LibraryStore.h"
#include "platform/AndroidPlatform.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#endif

namespace finily::files {

QString pick(QWidget* parent, const QString& title) {
    return QFileDialog::getOpenFileName(parent, title);
}

#ifdef Q_OS_ANDROID
namespace {

QString freePath(const QDir& dir, const QString& name) {
    const QFileInfo info(name);
    const QString ext = info.suffix().isEmpty() ? QString() : QLatin1Char('.') + info.suffix();
    QString path = dir.filePath(name);
    for (int n = 2; QFileInfo::exists(path); ++n)
        path = dir.filePath(QStringLiteral("%1 (%2)%3").arg(info.completeBaseName()).arg(n).arg(ext));
    return path;
}

bool sameContent(const QString& a, const QString& b) {
    QFile fa(a), fb(b);
    if (!fa.open(QIODevice::ReadOnly) || !fb.open(QIODevice::ReadOnly) || fa.size() != fb.size())
        return false;
    while (!fa.atEnd())
        if (fa.read(1 << 20) != fb.read(1 << 20))
            return false;
    return true;
}

// Copia lo elegido a la app. Los cuadernos van a la biblioteca, para seguir editándolos ahí.
QString bringIn(const QString& uri) {
    if (uri.isEmpty() || !uri.startsWith(QLatin1String("content:")))
        return uri;
    QString name = LibraryStore::sanitizeBaseName(QFileInfo(uri).fileName());
    if (name.isEmpty())
        name = QStringLiteral("archivo");
    const bool notebook = name.endsWith(QLatin1String(".finily"), Qt::CaseInsensitive);
    const QDir dir(notebook ? LibraryStore::resolveDirectory({})
                            : QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                                  + QStringLiteral("/Importados"));
    QDir().mkpath(dir.path());
    const QString temp = freePath(dir, name + QStringLiteral(".part"));
    QFile in(uri), out(temp);
    if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly))
        return {};
    bool ok = true;
    while (ok) {
        const QByteArray block = in.read(1 << 20);
        if (block.isEmpty())
            break;
        ok = out.write(block) == block.size();
    }
    ok = ok && in.error() == QFile::NoError && out.flush();
    out.close();
    if (!ok) {
        QFile::remove(temp);
        return {};
    }
    // El mismo archivo elegido otra vez no ocupa el doble.
    const QString known = dir.filePath(name);
    if (QFileInfo::exists(known) && sameContent(known, temp)) {
        QFile::remove(temp);
        return known;
    }
    const QString path = freePath(dir, name);
    return QFile::rename(temp, path) ? path : QString();
}

// Android no conoce estas extensiones y las dejaría en gris: se muestran todos los archivos.
QString androidFilter(const QString& filter) {
    return filter.contains(QLatin1String("*.finily")) || filter.contains(QLatin1String("*.enc")) ? QString() : filter;
}

QDir exportsDir() {
    const QDir dir(android::publicDirectory("Download") + QStringLiteral("/Finily"));
    QDir().mkpath(dir.path());
    return dir;
}

} // namespace

QString open(QWidget* parent, const QString& title, const QString&, const QString& filter) {
    return bringIn(QFileDialog::getOpenFileName(parent, title, {}, androidFilter(filter)));
}

QStringList openMany(QWidget* parent, const QString& title, const QString&, const QString& filter) {
    QStringList paths;
    for (const QString& uri : QFileDialog::getOpenFileNames(parent, title, {}, androidFilter(filter)))
        if (const QString path = bringIn(uri); !path.isEmpty())
            paths.append(path);
    return paths;
}

QString save(QWidget*, const QString&, const QString& suggested, const QString&, bool) {
    return freePath(exportsDir(), QFileInfo(suggested).fileName());
}

QString folder(QWidget*, const QString&, const QString&) {
    return exportsDir().path();
}

QString savedNotice(const QString& text) {
    return QCoreApplication::translate("finily::files", "%1 en Descargas/Finily").arg(text);
}

#else

QString open(QWidget* parent, const QString& title, const QString& dir, const QString& filter) {
    return QFileDialog::getOpenFileName(parent, title, dir, filter);
}

QStringList openMany(QWidget* parent, const QString& title, const QString& dir, const QString& filter) {
    return QFileDialog::getOpenFileNames(parent, title, dir, filter);
}

QString save(QWidget* parent, const QString& title, const QString& suggested, const QString& filter,
             bool confirmOverwrite) {
    return QFileDialog::getSaveFileName(parent, title, suggested, filter, nullptr,
                                        confirmOverwrite ? QFileDialog::Options() : QFileDialog::DontConfirmOverwrite);
}

QString folder(QWidget* parent, const QString& title, const QString& dir) {
    return QFileDialog::getExistingDirectory(parent, title, dir);
}

QString savedNotice(const QString& text) {
    return text;
}

#endif

} // namespace finily::files
