#pragma once

#include "engine/AudioNotesStore.h"
#include "ui/editor/EditorTheme.h"

#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

namespace finily {

class AudioSession;
class EditorIconButton;
class EditorPillButton;
class EditorSlider;

// Pastilla viva superior al grabar clase (punto rojo pulsante + cronómetro + Pausa + Detener).
class EditorAudioPill : public QWidget {
    Q_OBJECT

public:
    explicit EditorAudioPill(AudioSession* session, QWidget* parent = nullptr);

    void syncFromSession();
    void applyEditorTheme(bool dark);

signals:
    void openPanelRequested(const QRect& anchorInParent);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;

private:
    QRect pauseRect() const;
    QRect stopRect() const;

    QPointer<AudioSession> m_session;
    qint64 m_elapsedMs = 0;
    bool m_paused = false;
    bool m_dark = false;
    EditorPalette m_pal;
};

// Panel Apple limpio para grabar voz, listar las clases del cuaderno y reproducir con velocidad.
class EditorAudioPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorAudioPopover(AudioSession* session, QWidget* parent = nullptr);

    void setNotebookContext(const QString& notebookPath, int currentPage);
    void refresh();
    void applyEditorTheme(bool dark) override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    class ClipList;
    void layoutControls();
    void syncPlaybackBar();

    QPointer<AudioSession> m_session;
    QString m_notebookPath;
    int m_currentPage = 0;
    QVector<AudioRecording> m_clips;

    EditorPillButton* m_recordBtn = nullptr;
    EditorPillButton* m_pauseBtn = nullptr;
    EditorPillButton* m_stopBtn = nullptr;
    ClipList* m_list = nullptr;
    EditorSlider* m_seek = nullptr;
    EditorPillButton* m_speedBtn = nullptr;
    EditorIconButton* m_stopPlayBtn = nullptr;
};

} // namespace finily
