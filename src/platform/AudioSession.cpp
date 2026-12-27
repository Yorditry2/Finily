#include "platform/AudioSession.h"

#include "core/Utils.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniObject>
#endif

namespace finily {

AudioSession::AudioSession(QObject* parent)
    : QObject(parent) {
    m_tick.setInterval(250);
    connect(&m_tick, &QTimer::timeout, this, &AudioSession::onTick);
}

AudioSession::~AudioSession() {
    if (m_recState != RecState::Idle)
        stopRecording();
    stopPlayback();
}

qint64 AudioSession::elapsedMs() const {
#ifdef Q_OS_ANDROID
    if (m_recState == RecState::Idle)
        return 0;
    return qint64(QJniObject::callStaticMethod<jlong>("app/finily/FinilyAudioService", "elapsedMs", "()J"));
#else
    if (m_recState == RecState::Idle)
        return 0;
    if (m_recState == RecState::Paused)
        return m_recActiveMs;
    return m_recActiveMs + (m_recClock.isValid() ? m_recClock.elapsed() : 0);
#endif
}

bool AudioSession::startRecording(const QString& notebookPath, int startPage) {
    if (m_recState != RecState::Idle)
        stopRecording();
    stopPlayback();

#ifdef Q_OS_ANDROID
    const QJniObject ctx = QNativeInterface::QAndroidApplication::context();
    const bool allowed = ctx.isValid()
        && QJniObject::callStaticMethod<jboolean>("app/finily/FinilyAudioService", "hasRecordPermission",
                                                  "(Landroid/content/Context;)Z", ctx.object());
    if (!allowed) {
        if (ctx.isValid())
            ctx.callMethod<void>("requestRecordAudioPermission", "()V");
        emit errorOccurred(tr("Acepta el permiso de micrófono y toca Grabar clase de nuevo"));
        return false;
    }
    const QString path = AudioNotesStore::nextRecordingFilePath(notebookPath, QStringLiteral("m4a"));
    const QJniObject jpath = QJniObject::fromString(path);
    const bool ok = QJniObject::callStaticMethod<jboolean>(
        "app/finily/FinilyAudioService", "startRecording",
        "(Landroid/content/Context;Ljava/lang/String;)Z", ctx.object(), jpath.object<jstring>());
    if (!ok) {
        emit errorOccurred(tr("No se pudo iniciar la grabación de voz"));
        return false;
    }
#else
    QString tool = QStandardPaths::findExecutable(QStringLiteral("pw-record"));
    QStringList args;
    const QString path = AudioNotesStore::nextRecordingFilePath(notebookPath, QStringLiteral("wav"));
    if (!tool.isEmpty()) {
        args = {QStringLiteral("--channels=1"), QStringLiteral("--rate=16000"), path};
    } else {
        tool = QStandardPaths::findExecutable(QStringLiteral("arecord"));
        if (!tool.isEmpty())
            args = {QStringLiteral("-f"), QStringLiteral("S16_LE"), QStringLiteral("-c"), QStringLiteral("1"),
                    QStringLiteral("-r"), QStringLiteral("16000"), path};
    }
    if (tool.isEmpty()) {
        emit errorOccurred(tr("No se encontró grabadora de audio (pw-record o arecord)"));
        return false;
    }
    if (m_recProc) {
        m_recProc->kill();
        m_recProc->deleteLater();
    }
    m_recProc = new QProcess(this);
    m_recProc->start(tool, args);
    if (!m_recProc->waitForStarted(1500)) {
        m_recProc->deleteLater();
        m_recProc = nullptr;
        emit errorOccurred(tr("No se pudo iniciar la grabación de audio"));
        return false;
    }
#endif

    m_recNotebookPath = notebookPath;
    m_recFilePath = path;
    m_recCreatedIso = QDateTime::currentDateTime().toString(Qt::ISODate);
    m_recStartPage = startPage;
    m_recMarks.clear();
    m_recMarks.append(AudioMark{0, startPage, {}});
    m_recActiveMs = 0;
    m_recClock.start();
    m_recState = RecState::Recording;
    m_tick.start();
    emit recordingStateChanged();
    emit recordingTick(0);
    return true;
}

void AudioSession::togglePauseRecording() {
    if (m_recState == RecState::Idle)
        return;
#ifdef Q_OS_ANDROID
    if (m_recState == RecState::Recording) {
        if (QJniObject::callStaticMethod<jboolean>("app/finily/FinilyAudioService", "pauseRecording", "()Z"))
            m_recState = RecState::Paused;
    } else {
        if (QJniObject::callStaticMethod<jboolean>("app/finily/FinilyAudioService", "resumeRecording", "()Z"))
            m_recState = RecState::Recording;
    }
    emit recordingStateChanged();
#else
    emit errorOccurred(tr("La pausa en vivo está disponible en Android; en PC usa Detener"));
#endif
}

std::optional<AudioRecording> AudioSession::stopRecording() {
    if (m_recState == RecState::Idle)
        return std::nullopt;

    qint64 duration = 0;
#ifdef Q_OS_ANDROID
    duration = qint64(QJniObject::callStaticMethod<jlong>("app/finily/FinilyAudioService", "stopRecording", "()J"));
#else
    duration = elapsedMs();
    if (m_recProc) {
        m_recProc->terminate();
        if (!m_recProc->waitForFinished(1200))
            m_recProc->kill();
        m_recProc->deleteLater();
        m_recProc = nullptr;
    }
#endif
    m_recState = RecState::Idle;
    if (!m_isPlaying)
        m_tick.stop();

    const QFileInfo fi(m_recFilePath);
    if (!fi.exists() || fi.size() < 64) {
        QFile::remove(m_recFilePath);
        emit recordingStateChanged();
        return std::nullopt;
    }

    AudioRecording rec;
    rec.id = freshId();
    rec.fileName = fi.fileName();
    rec.title = QDateTime::currentDateTime().toString(QStringLiteral("'Clase' d MMM · HH:mm"));
    rec.createdIso = m_recCreatedIso;
    rec.durationMs = std::max<qint64>(duration, 500);
    rec.startPage = m_recStartPage;
    rec.marks = m_recMarks;

    AudioNotesStore::add(m_recNotebookPath, rec);
    emit recordingStateChanged();
    emit recordingsChanged();
    return rec;
}

void AudioSession::addPageMark(int pageIndex) {
    if (m_recState == RecState::Idle)
        return;
    if (!m_recMarks.isEmpty() && m_recMarks.constLast().pageIndex == pageIndex)
        return;
    m_recMarks.append(AudioMark{elapsedMs(), pageIndex, {}});
}

bool AudioSession::play(const QString& notebookPath, const AudioRecording& rec) {
    const QString path = AudioNotesStore::audioFilePath(notebookPath, rec);
    if (!QFileInfo::exists(path)) {
        emit errorOccurred(tr("No se encontró el archivo de audio"));
        return false;
    }
    stopPlayback();

#ifdef Q_OS_ANDROID
    const QJniObject jpath = QJniObject::fromString(path);
    const bool ok = QJniObject::callStaticMethod<jboolean>(
        "app/finily/FinilyAudioService", "startPlayback", "(Ljava/lang/String;)Z", jpath.object<jstring>());
    if (!ok) {
        emit errorOccurred(tr("No se pudo reproducir la grabación"));
        return false;
    }
    m_playDurMs = qint64(QJniObject::callStaticMethod<jint>("app/finily/FinilyAudioService", "playbackDurationMs", "()I"));
#else
    QString tool = QStandardPaths::findExecutable(QStringLiteral("ffplay"));
    QStringList args;
    if (!tool.isEmpty()) {
        args = {QStringLiteral("-nodisp"), QStringLiteral("-autoexit"), QStringLiteral("-loglevel"), QStringLiteral("quiet"), path};
    } else {
        tool = QStandardPaths::findExecutable(QStringLiteral("pw-play"));
        if (!tool.isEmpty()) {
            args = {path};
        } else {
            tool = QStandardPaths::findExecutable(QStringLiteral("aplay"));
            if (!tool.isEmpty())
                args = {path};
        }
    }
    if (tool.isEmpty()) {
        emit errorOccurred(tr("No se encontró reproductor de audio (ffplay, pw-play o aplay)"));
        return false;
    }
    m_playProc = new QProcess(this);
    connect(m_playProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this] {
        stopPlayback();
    });
    m_playProc->start(tool, args);
    m_playClock.start();
    m_playDurMs = rec.durationMs;
#endif
    m_playingId = rec.id;
    m_playPosMs = 0;
    m_isPlaying = true;
    m_tick.start();
    emit playbackStateChanged();
    return true;
}

void AudioSession::togglePausePlayback() {
    if (m_playingId.isEmpty())
        return;
#ifdef Q_OS_ANDROID
    if (m_isPlaying) {
        QJniObject::callStaticMethod<void>("app/finily/FinilyAudioService", "pausePlayback", "()V");
        m_isPlaying = false;
    } else {
        QJniObject::callStaticMethod<void>("app/finily/FinilyAudioService", "resumePlayback", "()V");
        m_isPlaying = true;
    }
    emit playbackStateChanged();
#endif
}

void AudioSession::seekPlayback(qint64 ms) {
    if (m_playingId.isEmpty())
        return;
    const qint64 clamped = std::clamp<qint64>(ms, 0, std::max<qint64>(0, m_playDurMs));
#ifdef Q_OS_ANDROID
    QJniObject::callStaticMethod<void>("app/finily/FinilyAudioService", "seekPlayback", "(I)V", jint(clamped));
#endif
    m_playPosMs = clamped;
    emit playbackStateChanged();
}

void AudioSession::cyclePlaybackSpeed() {
    m_speed = (m_speed < 1.25) ? 1.5 : (m_speed < 1.75 ? 2.0 : 1.0);
#ifdef Q_OS_ANDROID
    QJniObject::callStaticMethod<void>("app/finily/FinilyAudioService", "setPlaybackSpeed", "(F)V", jfloat(m_speed));
#endif
    emit playbackStateChanged();
}

void AudioSession::stopPlayback() {
#ifdef Q_OS_ANDROID
    QJniObject::callStaticMethod<void>("app/finily/FinilyAudioService", "stopPlayback", "()V");
#else
    if (m_playProc) {
        m_playProc->disconnect(this);
        m_playProc->terminate();
        if (!m_playProc->waitForFinished(400))
            m_playProc->kill();
        m_playProc->deleteLater();
        m_playProc = nullptr;
    }
#endif
    const bool had = !m_playingId.isEmpty() || m_isPlaying;
    m_playingId.clear();
    m_isPlaying = false;
    m_playPosMs = 0;
    m_playDurMs = 0;
    if (m_recState == RecState::Idle)
        m_tick.stop();
    if (had)
        emit playbackStateChanged();
}

void AudioSession::onTick() {
    if (m_recState != RecState::Idle)
        emit recordingTick(elapsedMs());
    if (!m_playingId.isEmpty()) {
#ifdef Q_OS_ANDROID
        const bool playing = QJniObject::callStaticMethod<jboolean>("app/finily/FinilyAudioService", "isPlaying", "()Z");
        m_playPosMs = qint64(QJniObject::callStaticMethod<jint>("app/finily/FinilyAudioService", "playbackPositionMs", "()I"));
        m_playDurMs = std::max(m_playDurMs,
                               qint64(QJniObject::callStaticMethod<jint>("app/finily/FinilyAudioService", "playbackDurationMs", "()I")));
        if (!playing && m_isPlaying && m_playDurMs > 0 && m_playPosMs >= m_playDurMs - 300) {
            stopPlayback();
            return;
        }
#else
        if (m_playClock.isValid() && m_isPlaying)
            m_playPosMs = std::min(m_playDurMs, m_playClock.elapsed());
#endif
        emit playbackStateChanged();
    }
}

} // namespace finily
