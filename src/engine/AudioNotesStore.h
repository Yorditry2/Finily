#pragma once

#include <QString>
#include <QVector>

namespace finily {

struct AudioMark {
    qint64 timeMs = 0;
    int pageIndex = 0;
    QString strokeId; // reservado para «tocar un trazo y oír lo que se decía»
};

struct AudioRecording {
    QString id;
    QString fileName;        // ej. "rec_20261227_151000.m4a"
    QString title;           // ej. "Clase 27 dic · 15:10"
    QString createdIso;
    qint64 durationMs = 0;
    int startPage = 0;
    QVector<AudioMark> marks;
    // Campos modulares preparados para sincronización futura con Google Drive
    QString cloudProvider;   // "" o "google_drive"
    QString cloudRemoteId;
    QString cloudSyncedIso;
};

// Almacenamiento modular sidecar (<cuaderno>.finily.audio/recordings.json + clips).
// Mantiene el archivo .finily ligero y permite sincronizar audios incrementalmente con Drive.
class AudioNotesStore {
public:
    static QString directoryForNotebook(const QString& notebookPath);
    static QString audioFilePath(const QString& notebookPath, const AudioRecording& rec);
    static QString nextRecordingFilePath(const QString& notebookPath, const QString& ext = QStringLiteral("m4a"));

    static QVector<AudioRecording> list(const QString& notebookPath);
    static bool add(const QString& notebookPath, const AudioRecording& rec);
    static bool rename(const QString& notebookPath, const QString& id, const QString& newTitle);
    static bool remove(const QString& notebookPath, const QString& id);

    static QString formatDuration(qint64 ms);
};

} // namespace finily
