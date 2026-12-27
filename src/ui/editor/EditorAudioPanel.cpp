#include "ui/editor/EditorAudioPanel.h"

#include "platform/AudioSession.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorSheet.h"

#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QTabletEvent>

#include <algorithm>
#include <cmath>

namespace finily {

// ---------------- EditorAudioPill ----------------

EditorAudioPill::EditorAudioPill(AudioSession* session, QWidget* parent)
    : QWidget(parent), m_session(session) {
    m_pal = editorPaletteFor(false);
    setFixedSize(218, 38);
    setCursor(Qt::PointingHandCursor);
    hide();
    if (m_session) {
        connect(m_session, &AudioSession::recordingStateChanged, this, &EditorAudioPill::syncFromSession);
        connect(m_session, &AudioSession::recordingTick, this, [this](qint64 ms) {
            m_elapsedMs = ms;
            update();
        });
    }
}

void EditorAudioPill::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    update();
}

void EditorAudioPill::syncFromSession() {
    if (!m_session || !m_session->isRecordingOrPaused()) {
        hide();
        return;
    }
    m_paused = m_session->recState() == AudioSession::RecState::Paused;
    m_elapsedMs = m_session->elapsedMs();
    show();
    update();
}

QRect EditorAudioPill::pauseRect() const { return QRect(width() - 68, 5, 28, 28); }
QRect EditorAudioPill::stopRect() const { return QRect(width() - 34, 5, 28, 28); }

void EditorAudioPill::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(QPen(m_pal.sep, 1.0));
    p.setBrush(m_pal.panel);
    p.drawRoundedRect(r, 19.0, 19.0);

    // Punto rojo (grabando) o ámbar (pausado)
    p.setPen(Qt::NoPen);
    p.setBrush(m_paused ? QColor(QStringLiteral("#F59E0B")) : QColor(QStringLiteral("#FF3B30")));
    p.drawEllipse(QPointF(18.0, height() * 0.5), 5.0, 5.0);

    p.setFont(editorTabularFont(14.0, QFont::DemiBold));
    p.setPen(m_pal.text);
    p.drawText(QRectF(30.0, 0.0, 112.0, height()), Qt::AlignLeft | Qt::AlignVCenter,
               AudioNotesStore::formatDuration(m_elapsedMs));

    const QRectF pr = pauseRect();
    p.setPen(Qt::NoPen);
    p.setBrush(m_pal.fill1);
    p.drawEllipse(pr);
    if (m_paused) {
        p.setBrush(m_pal.text);
        const QPointF c = pr.center();
        p.drawPolygon(QPolygonF{{c.x() - 3.5, c.y() - 5.0}, {c.x() + 5.0, c.y()}, {c.x() - 3.5, c.y() + 5.0}});
    } else {
        p.setBrush(m_pal.text);
        const QPointF c = pr.center();
        p.drawRoundedRect(QRectF(c.x() - 4.5, c.y() - 5.0, 3.0, 10.0), 1.0, 1.0);
        p.drawRoundedRect(QRectF(c.x() + 1.5, c.y() - 5.0, 3.0, 10.0), 1.0, 1.0);
    }

    const QRectF sr = stopRect();
    p.setBrush(QColor(QStringLiteral("#FF3B30")));
    p.drawEllipse(sr);
    p.setBrush(Qt::white);
    const QPointF sc = sr.center();
    p.drawRoundedRect(QRectF(sc.x() - 4.5, sc.y() - 4.5, 9.0, 9.0), 2.0, 2.0);
}

void EditorAudioPill::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !m_session)
        return;
    const QPoint pos = event->position().toPoint();
    if (stopRect().contains(pos)) {
        m_session->stopRecording();
        return;
    }
    if (pauseRect().contains(pos)) {
        m_session->togglePauseRecording();
        return;
    }
    emit openPanelRequested(geometry());
}

void EditorAudioPill::tabletEvent(QTabletEvent* event) {
    event->ignore();
}

// ---------------- ClipList ----------------

class EditorAudioPopover::ClipList : public EditorScrollView {
public:
    explicit ClipList(QWidget* parent) : EditorScrollView(parent) {}

    std::function<void(int)> onPlayToggle;
    std::function<void(int)> onDelete;

    void setData(const QVector<AudioRecording>& clips, const QString& playingId, bool isPlaying) {
        m_clips = clips;
        m_playingId = playingId;
        m_isPlaying = isPlaying;
        setContentHeight(std::max<qreal>(0.0, m_clips.size() * kRowH));
        update();
    }

protected:
    static constexpr qreal kRowH = 58.0;
    QRectF playRect(int i) const { return QRectF(4.0, i * kRowH + 11.0, 36.0, 36.0); }
    QRectF delRect(int i) const { return QRectF(width() - 36.0, i * kRowH + 13.0, 32.0, 32.0); }

    int itemAt(const QPointF& pos) const override {
        const int i = int(std::floor(pos.y() / kRowH));
        if (i < 0 || i >= m_clips.size())
            return -1;
        if (delRect(i).contains(pos))
            return i * 2 + 1;
        return i * 2;
    }

    void itemTapped(int code) override {
        const int i = code / 2;
        if (i < 0 || i >= m_clips.size())
            return;
        if (code % 2 == 1) {
            if (onDelete)
                onDelete(i);
        } else if (onPlayToggle) {
            onPlayToggle(i);
        }
    }

    void paintContent(QPainter& p, const QRectF& visible) override {
        if (m_clips.isEmpty()) {
            p.setFont(editorFont(13.5, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(QRectF(14.0, 22.0, width() - 28.0, 72.0), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
                       QStringLiteral("Graba la clase en voz mientras tomas apuntes. Se guarda junto a este cuaderno."));
            return;
        }
        for (int i = 0; i < m_clips.size(); ++i) {
            const QRectF r(0.0, i * kRowH, width(), kRowH - 4.0);
            if (!r.intersects(visible))
                continue;
            const AudioRecording& rec = m_clips.at(i);
            const bool active = rec.id == m_playingId;
            if (active || (m_hover >= 0 && m_hover / 2 == i)) {
                p.setPen(Qt::NoPen);
                p.setBrush(active ? m_pal.fill2 : m_pal.fill1);
                p.drawRoundedRect(r, 12.0, 12.0);
            }
            const QRectF pr = playRect(i);
            p.setPen(Qt::NoPen);
            p.setBrush(active ? m_pal.selectionBlue : m_pal.fill2);
            p.drawEllipse(pr);
            const QPointF c = pr.center();
            p.setBrush(active ? Qt::white : m_pal.text);
            if (active && m_isPlaying) {
                p.drawRoundedRect(QRectF(c.x() - 4.5, c.y() - 5.5, 3.0, 11.0), 1.0, 1.0);
                p.drawRoundedRect(QRectF(c.x() + 1.5, c.y() - 5.5, 3.0, 11.0), 1.0, 1.0);
            } else {
                p.drawPolygon(QPolygonF{{c.x() - 3.5, c.y() - 5.5}, {c.x() + 5.5, c.y()}, {c.x() - 3.5, c.y() + 5.5}});
            }

            const QRectF textBox(48.0, r.top() + 8.0, std::max(40.0, width() - 92.0), 22.0);
            p.setFont(editorFont(14.0, active ? QFont::DemiBold : QFont::Medium));
            p.setPen(m_pal.text);
            p.drawText(textBox, Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(rec.title, Qt::ElideRight, int(textBox.width())));
            const QString meta = QStringLiteral("%1 · Pág. %2")
                .arg(AudioNotesStore::formatDuration(rec.durationMs))
                .arg(rec.startPage + 1);
            p.setFont(editorTabularFont(12.0, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(QRectF(48.0, r.top() + 29.0, textBox.width(), 18.0), Qt::AlignLeft | Qt::AlignVCenter, meta);

            const QRectF dr = delRect(i);
            paintUiIcon(&p, dr.adjusted(7.0, 7.0, -7.0, -7.0), QStringLiteral("trash"),
                        m_hover == i * 2 + 1 ? m_pal.danger : m_pal.text2);
        }
    }

private:
    QVector<AudioRecording> m_clips;
    QString m_playingId;
    bool m_isPlaying = false;
};

// ---------------- EditorAudioPopover ----------------

EditorAudioPopover::EditorAudioPopover(AudioSession* session, QWidget* parent)
    : EditorGlassCard(parent), m_session(session) {
    setCornerRadius(18.0);
    setFixedSize(336, 320);

    m_recordBtn = new EditorPillButton(tr("Grabar clase"), true, this);
    connect(m_recordBtn, &EditorPillButton::clicked, this, [this] {
        if (m_session)
            m_session->startRecording(m_notebookPath, m_currentPage);
    });

    m_pauseBtn = new EditorPillButton(tr("Pausar"), false, this);
    connect(m_pauseBtn, &EditorPillButton::clicked, this, [this] {
        if (m_session)
            m_session->togglePauseRecording();
    });

    m_stopBtn = new EditorPillButton(tr("Detener"), true, this);
    m_stopBtn->setDanger(true);
    connect(m_stopBtn, &EditorPillButton::clicked, this, [this] {
        if (m_session)
            m_session->stopRecording();
    });

    m_list = new ClipList(this);
    m_list->onPlayToggle = [this](int i) {
        if (!m_session || i < 0 || i >= m_clips.size())
            return;
        const AudioRecording& rec = m_clips.at(i);
        if (m_session->playingId() == rec.id)
            m_session->togglePausePlayback();
        else
            m_session->play(m_notebookPath, rec);
    };
    m_list->onDelete = [this](int i) {
        if (i < 0 || i >= m_clips.size())
            return;
        const QString id = m_clips.at(i).id;
        if (m_session && m_session->playingId() == id)
            m_session->stopPlayback();
        AudioNotesStore::remove(m_notebookPath, id);
        refresh();
    };

    m_seek = new EditorSlider(this);
    m_seek->setFixedHeight(26);
    connect(m_seek, &EditorSlider::valueChanged, this, [this](double v) {
        if (m_session)
            m_session->seekPlayback(qint64(v));
    });

    m_speedBtn = new EditorPillButton(QStringLiteral("1×"), false, this);
    connect(m_speedBtn, &EditorPillButton::clicked, this, [this] {
        if (m_session)
            m_session->cyclePlaybackSpeed();
    });

    m_stopPlayBtn = new EditorIconButton(QStringLiteral("x"), QStringLiteral("ui"), this);
    m_stopPlayBtn->setFixedSize(30, 30);
    m_stopPlayBtn->setIconSizePx(14.0);
    m_stopPlayBtn->setRound(true);
    connect(m_stopPlayBtn, &EditorIconButton::clicked, this, [this] {
        if (m_session)
            m_session->stopPlayback();
    });

    if (m_session) {
        connect(m_session, &AudioSession::recordingStateChanged, this, &EditorAudioPopover::refresh);
        connect(m_session, &AudioSession::recordingsChanged, this, &EditorAudioPopover::refresh);
        connect(m_session, &AudioSession::recordingTick, this, [this](qint64) { update(); });
        connect(m_session, &AudioSession::playbackStateChanged, this, &EditorAudioPopover::syncPlaybackBar);
    }

    hide();
}

void EditorAudioPopover::setNotebookContext(const QString& notebookPath, int currentPage) {
    m_notebookPath = notebookPath;
    m_currentPage = currentPage;
    refresh();
}

void EditorAudioPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_recordBtn->applyEditorTheme(dark);
    m_pauseBtn->applyEditorTheme(dark);
    m_stopBtn->applyEditorTheme(dark);
    m_list->applyEditorTheme(dark);
    m_seek->applyEditorTheme(dark);
    m_speedBtn->applyEditorTheme(dark);
    m_stopPlayBtn->applyEditorTheme(dark);
}

void EditorAudioPopover::refresh() {
    m_clips = AudioNotesStore::list(m_notebookPath);
    const QString playingId = m_session ? m_session->playingId() : QString();
    const bool playing = m_session && m_session->isPlaying();
    m_list->setData(m_clips, playingId, playing);
    layoutControls();
    syncPlaybackBar();
    update();
}

void EditorAudioPopover::syncPlaybackBar() {
    const bool hasPlay = m_session && !m_session->playingId().isEmpty();
    m_seek->setVisible(hasPlay);
    m_speedBtn->setVisible(hasPlay);
    m_stopPlayBtn->setVisible(hasPlay);
    if (hasPlay) {
        const QSignalBlocker b(m_seek);
        m_seek->setRange(0.0, double(std::max<qint64>(1, m_session->playbackDurationMs())), 250.0);
        m_seek->setValue(double(m_session->playbackPositionMs()));
        m_seek->setFillColor(m_pal.selectionBlue);
        const double sp = m_session->playbackSpeed();
        m_speedBtn->setText(std::abs(sp - 1.5) < 0.05 ? QStringLiteral("1.5×")
                          : std::abs(sp - 2.0) < 0.05 ? QStringLiteral("2×")
                                                      : QStringLiteral("1×"));
        m_speedBtn->setGeometry(width() - 102, height() - 40, 52, 28);
    }
    if (m_session)
        m_list->setData(m_clips, m_session->playingId(), m_session->isPlaying());
    layoutControls();
    update();
}

void EditorAudioPopover::layoutControls() {
    const bool rec = m_session && m_session->isRecordingOrPaused();
    const bool paused = m_session && m_session->recState() == AudioSession::RecState::Paused;
    const bool hasPlay = m_session && !m_session->playingId().isEmpty();

    const int listH = m_clips.isEmpty() ? 98 : std::clamp(int(m_clips.size()) * 58, 72, 224);
    const int playBarH = hasPlay ? 58 : 0;
    const int totalH = 44 + 52 + listH + playBarH + 14;
    setFixedSize(336, totalH);

    m_recordBtn->setVisible(!rec);
    m_pauseBtn->setVisible(rec);
    m_stopBtn->setVisible(rec);
    if (!rec) {
        m_recordBtn->setGeometry(14, 46, width() - 28, 40);
    } else {
        m_pauseBtn->setText(paused ? tr("Seguir") : tr("Pausar"));
        m_pauseBtn->setGeometry(14, 46, 126, 40);
        m_stopBtn->setGeometry(148, 46, width() - 162, 40);
    }

    m_list->setGeometry(12, 96, width() - 24, listH);

    if (hasPlay) {
        const int py = height() - 42;
        m_seek->setGeometry(14, py + 1, width() - 126, 26);
        m_speedBtn->setGeometry(width() - 102, py, 52, 28);
        m_stopPlayBtn->move(width() - 42, py - 1);
    }
}

void EditorAudioPopover::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.setFont(editorFont(15.0, QFont::DemiBold));
    p.setPen(m_pal.text);
    p.drawText(QRectF(16.0, 10.0, 210.0, 28.0), Qt::AlignLeft | Qt::AlignVCenter, tr("Grabaciones de clase"));

    QString rightLabel;
    if (m_session && m_session->isRecordingOrPaused())
        rightLabel = AudioNotesStore::formatDuration(m_session->elapsedMs());
    else if (!m_clips.isEmpty())
        rightLabel = m_clips.size() == 1 ? tr("1 audio") : tr("%1 audios").arg(m_clips.size());
    if (!rightLabel.isEmpty()) {
        p.setFont(editorTabularFont(12.5, QFont::Medium));
        p.setPen(m_session && m_session->isRecordingOrPaused() ? QColor(QStringLiteral("#FF3B30")) : m_pal.text2);
        p.drawText(QRectF(width() - 116.0, 10.0, 100.0, 28.0), Qt::AlignRight | Qt::AlignVCenter, rightLabel);
    }

    if (m_session && !m_session->playingId().isEmpty()) {
        const int lineY = height() - 56;
        p.setPen(QPen(m_pal.sep, 1.0));
        p.drawLine(QPointF(14.0, lineY), QPointF(width() - 14.0, lineY));
        p.setFont(editorTabularFont(11.5, QFont::Medium));
        p.setPen(m_pal.text2);
        const QString timeStr = QStringLiteral("%1 / %2")
            .arg(AudioNotesStore::formatDuration(m_session->playbackPositionMs()),
                 AudioNotesStore::formatDuration(m_session->playbackDurationMs()));
        p.drawText(QRectF(16.0, lineY + 3.0, width() - 32.0, 14.0), Qt::AlignLeft | Qt::AlignVCenter, timeStr);
    }
}

} // namespace finily
