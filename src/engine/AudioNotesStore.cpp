#include "engine/AudioNotesStore.h"

#include "core/Utils.h"
#include "engine/LibraryStore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>

namespace finily {

namespace {
bool isSafeFileName(const QString& name) {
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String(".."))
        return false;
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))
        || name.contains(QLatin1Char('\0')))
        return false;
    return QFileInfo(name).fileName() == name;
}

QString manifestPath(const QString& dir) {
    return QDir(dir).filePath(QStringLiteral("recordings.json"));
}

QVector<AudioRecording> readManifest(const QString& dir) {
    QVector<AudioRecording> out;
    QFile file(manifestPath(dir));
    if (!file.open(QIODevice::ReadOnly))
        return out;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isArray())
        return out;
    for (const QJsonValue& v : doc.array()) {
        if (!v.isObject())
            continue;
        const QJsonObject o = v.toObject();
        AudioRecording r;
        r.id = o.value(QStringLiteral("id")).toString();
        r.fileName = o.value(QStringLiteral("fileName")).toString();
        r.title = o.value(QStringLiteral("title")).toString();
        r.createdIso = o.value(QStringLiteral("createdIso")).toString();
        r.durationMs = qint64(o.value(QStringLiteral("durationMs")).toDouble(0));
        r.startPage = o.value(QStringLiteral("startPage")).toInt(0);
        r.cloudProvider = o.value(QStringLiteral("cloudProvider")).toString();
        r.cloudRemoteId = o.value(QStringLiteral("cloudRemoteId")).toString();
        r.cloudSyncedIso = o.value(QStringLiteral("cloudSyncedIso")).toString();
        for (const QJsonValue& mv : o.value(QStringLiteral("marks")).toArray()) {
            const QJsonObject mo = mv.toObject();
            r.marks.append({
                qint64(mo.value(QStringLiteral("timeMs")).toDouble(0)),
                mo.value(QStringLiteral("pageIndex")).toInt(0),
                mo.value(QStringLiteral("strokeId")).toString()
            });
        }
        if (!r.id.isEmpty() && isSafeFileName(r.fileName))
            out.append(r);
    }
    return out;
}

bool writeManifest(const QString& dir, const QVector<AudioRecording>& items) {
    if (!QDir().mkpath(dir))
        return false;
    QJsonArray arr;
    for (const AudioRecording& r : items) {
        QJsonObject o;
        o.insert(QStringLiteral("id"), r.id);
        o.insert(QStringLiteral("fileName"), r.fileName);
        o.insert(QStringLiteral("title"), r.title);
        o.insert(QStringLiteral("createdIso"), r.createdIso);
        o.insert(QStringLiteral("durationMs"), double(r.durationMs));
        o.insert(QStringLiteral("startPage"), r.startPage);
        if (!r.cloudProvider.isEmpty())
            o.insert(QStringLiteral("cloudProvider"), r.cloudProvider);
        if (!r.cloudRemoteId.isEmpty())
            o.insert(QStringLiteral("cloudRemoteId"), r.cloudRemoteId);
        if (!r.cloudSyncedIso.isEmpty())
            o.insert(QStringLiteral("cloudSyncedIso"), r.cloudSyncedIso);
        if (!r.marks.isEmpty()) {
            QJsonArray marks;
            for (const AudioMark& m : r.marks) {
                QJsonObject mo;
                mo.insert(QStringLiteral("timeMs"), double(m.timeMs));
                mo.insert(QStringLiteral("pageIndex"), m.pageIndex);
                if (!m.strokeId.isEmpty())
                    mo.insert(QStringLiteral("strokeId"), m.strokeId);
                marks.append(mo);
            }
            o.insert(QStringLiteral("marks"), marks);
        }
        arr.append(o);
    }
    QSaveFile out(manifestPath(dir));
    if (!out.open(QIODevice::WriteOnly))
        return false;
    const QByteArray payload = QJsonDocument(arr).toJson(QJsonDocument::Indented);
    if (out.write(payload) != payload.size())
        return false;
    return out.commit();
}
} // namespace

QString AudioNotesStore::directoryForNotebook(const QString& notebookPath) {
    if (!notebookPath.trimmed().isEmpty())
        return notebookPath + QStringLiteral(".audio");
    return QDir(LibraryStore::resolveDirectory()).filePath(QStringLiteral(".audio_borrador"));
}

QString AudioNotesStore::audioFilePath(const QString& notebookPath, const AudioRecording& rec) {
    if (!isSafeFileName(rec.fileName))
        return {};
    return QDir(directoryForNotebook(notebookPath)).filePath(rec.fileName);
}

QString AudioNotesStore::nextRecordingFilePath(const QString& notebookPath, const QString& ext) {
    const QString dir = directoryForNotebook(notebookPath);
    QDir().mkpath(dir);
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    const QString cleanExt = ext.startsWith(QLatin1Char('.')) ? ext.mid(1) : ext;
    QString candidate = QDir(dir).filePath(QStringLiteral("rec_%1.%2").arg(stamp, cleanExt));
    int n = 1;
    while (QFileInfo::exists(candidate)) {
        candidate = QDir(dir).filePath(QStringLiteral("rec_%1_%2.%3").arg(stamp).arg(n++).arg(cleanExt));
    }
    return candidate;
}

QVector<AudioRecording> AudioNotesStore::list(const QString& notebookPath) {
    const QString dir = directoryForNotebook(notebookPath);
    QVector<AudioRecording> items = readManifest(dir);
    QVector<AudioRecording> existing;
    existing.reserve(items.size());
    for (const AudioRecording& r : std::as_const(items)) {
        if (QFileInfo::exists(QDir(dir).filePath(r.fileName)))
            existing.append(r);
    }
    std::sort(existing.begin(), existing.end(), [](const AudioRecording& a, const AudioRecording& b) {
        return a.createdIso > b.createdIso;
    });
    return existing;
}

bool AudioNotesStore::add(const QString& notebookPath, const AudioRecording& rec) {
    if (rec.id.isEmpty() || !isSafeFileName(rec.fileName))
        return false;
    const QString dir = directoryForNotebook(notebookPath);
    QVector<AudioRecording> items = readManifest(dir);
    items.prepend(rec);
    return writeManifest(dir, items);
}

bool AudioNotesStore::rename(const QString& notebookPath, const QString& id, const QString& newTitle) {
    const QString dir = directoryForNotebook(notebookPath);
    QVector<AudioRecording> items = readManifest(dir);
    const QString cleaned = newTitle.trimmed().left(80);
    if (cleaned.isEmpty())
        return false;
    bool changed = false;
    for (AudioRecording& r : items) {
        if (r.id == id) {
            r.title = cleaned;
            changed = true;
            break;
        }
    }
    return changed && writeManifest(dir, items);
}

bool AudioNotesStore::remove(const QString& notebookPath, const QString& id) {
    const QString dir = directoryForNotebook(notebookPath);
    QVector<AudioRecording> items = readManifest(dir);
    QString fileName;
    const qsizetype before = items.size();
    items.removeIf([&](const AudioRecording& r) {
        if (r.id == id) {
            fileName = r.fileName;
            return true;
        }
        return false;
    });
    if (items.size() == before)
        return false;
    if (isSafeFileName(fileName))
        QFile::remove(QDir(dir).filePath(fileName));
    return writeManifest(dir, items);
}

QString AudioNotesStore::formatDuration(qint64 ms) {
    const qint64 totalSec = std::max<qint64>(0, ms / 1000);
    const qint64 h = totalSec / 3600;
    const qint64 m = (totalSec % 3600) / 60;
    const qint64 s = totalSec % 60;
    if (h > 0)
        return QStringLiteral("%1:%2:%3").arg(h).arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0'));
    return QStringLiteral("%1:%2").arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0'));
}

} // namespace finily
