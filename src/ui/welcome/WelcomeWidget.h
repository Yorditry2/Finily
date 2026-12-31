#pragma once

#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>

namespace finily::welcome {

class Button;

class WelcomeWidget final : public QWidget {
    Q_OBJECT

public:
    explicit WelcomeWidget(QWidget* parent = nullptr);
    ~WelcomeWidget() override;
    void start();
    int currentStop() const { return m_to; }

signals:
    void finished();

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void keyPressEvent(QKeyEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    double elapsed() const;
    void goTo(int stop);
    void tick();
    void layoutControls();

    Button* m_next;
    Button* m_skip;
    Button* m_begin;
    QElapsedTimer m_clock;
    QTimer m_timer;
    int m_from = 0;
    int m_to = 1;
    double m_delay = .35;
    double m_oldTextOpacity = 0;
    double m_frameTime = -.35;
    bool m_night = false;
};

} // namespace finily::welcome
