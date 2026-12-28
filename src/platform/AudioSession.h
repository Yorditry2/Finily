#pragma once

#include "engine/AudioNotesStore.h"

#include <QElapsedTimer>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>
#include <QVector>

#include <optional>

namespace finily {

// Controlador multiplataforma de grabación de voz de clase y reproducción ligera.
// Android: delega en FinilyAudioService (ForegroundService de micrófono, sigue con pantalla apagada).
// Windows: usa MCI waveaudio nativo (winmm.dll del sistema, sin DLLs extra).
// Linux escritorio: usa pw-record/arecord y ffplay/pw-play/aplay si están disponibles.
class AudioSession : public QObject {
    Q_OBJECT

public:
    enum class RecState { Idle, Recording, Paused };

    explicit AudioSession(QObject* parent = nullptr);
    ~AudioSession() override;

    RecState recState() const { return m_recState; }
    bool isRecordingOrPaused() const { return m_recState != RecState::Idle; }
    qint64 elapsedMs() const;

    bool startRecording(const QString& notebookPath, int startPage);
    void togglePauseRecording();
    std::optional<AudioRecording> stopRecording();
    void addPageMark(int pageIndex);

    QString playingId() const { return m_playingId; }
    bool isPlaying() const { return m_isPlaying; }
    qint64 playbackPositionMs() const { return m_playPosMs; }
    qint64 playbackDurationMs() const { return m_playDurMs; }
    double playbackSpeed() const { return m_speed; }

    bool play(const QString& notebookPath, const AudioRecording& rec);
    void togglePausePlayback();
    void seekPlayback(qint64 ms);
    void cyclePlaybackSpeed();
    void stopPlayback();

signals:
    void recordingStateChanged();
    void recordingTick(qint64 elapsedMs);
    void playbackStateChanged();
    void recordingsChanged();
    void errorOccurred(const QString& message);

private:
    void onTick();

    RecState m_recState = RecState::Idle;
    QString m_recNotebookPath;
    QString m_recFilePath;
    QString m_recCreatedIso;
    int m_recStartPage = 0;
    QVector<AudioMark> m_recMarks;
    qint64 m_recActiveMs = 0;
    QElapsedTimer m_recClock;

    QString m_playingId;
    bool m_isPlaying = false;
    qint64 m_playPosMs = 0;
    qint64 m_playDurMs = 0;
    double m_speed = 1.0;

    QTimer m_tick;
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_WIN)
    QProcess* m_recProc = nullptr;
    QProcess* m_playProc = nullptr;
    QElapsedTimer m_playClock;
#endif
};

} // namespace finily
