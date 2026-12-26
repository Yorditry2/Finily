#pragma once

#include <QRect>
#include <QWidget>

#include <functional>

class QPropertyAnimation;
class QTimer;

namespace finily {

// El aviso de abajo, igual en Inicio y en el editor: un texto, con acción opcional («Deshacer») o progreso.
class Toast : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal progress READ progress WRITE setProgress)

public:
    explicit Toast(QWidget* parent = nullptr);

    qreal progress() const { return m_progress; }
    void setProgress(qreal p);

    void showMessage(const QString& text, const QString& actionText = {},
                     std::function<void()> action = {}, const QString& icon = {}); // solo «alert» se dibuja
    void showProgress(const QString& text, int done, int total, std::function<void()> onCancel);
    bool hasAction() const;
    void triggerAction();
    void dismiss();
    // Se centra en esta zona y se apoya en su borde de abajo.
    void setArea(const QRect& area);
    void applyTheme(bool dark);

signals:
    void visibilityChanged(); // también si cambia de sitio o de tamaño: el editor recorta su capa a lo que se ve

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void place();
    void open();
    QRect actionRect() const;
    int actionWidth() const;
    int counterWidth() const;

    QString m_icon;
    QString m_text;
    QString m_actionText;
    std::function<void()> m_action;
    bool m_isProgress = false;
    int m_done = 0;
    int m_total = 0;
    QRect m_area;
    QTimer* m_timer = nullptr;
    QPropertyAnimation* m_anim = nullptr;
    qreal m_progress = 1.0;
    bool m_closing = false;
    bool m_hover = false; // sobre la acción
    bool m_dark = false;
};

// Ventana de confirmación, igual en Inicio y en el editor. Cubre a su padre.
class ConfirmDialog : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal progress READ progress WRITE setProgress)

public:
    enum Result { Cancelled, Confirmed, Alternative };

    explicit ConfirmDialog(QWidget* parent = nullptr);

    qreal progress() const { return m_progress; }
    void setProgress(qreal p);

    void applyTheme(bool dark);
    void ask(const QString& title, const QString& body, const QString& confirmText,
             std::function<void()> onConfirm, bool danger = true);
    // Igual, pero espera la respuesta. «alternative» añade un botón rojo entre los otros dos.
    Result exec(const QString& title, const QString& body, const QString& confirmText, bool danger,
                const QString& alternative = {});
    void cancel() { finish(Cancelled); }

signals:
    void visibilityChanged();
    void finished(int result);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    struct Button {
        QString text;
        Result result;
    };
    void open(const QString& title, const QString& body, bool danger);
    int cardWidth() const;
    QRect cardRect() const;
    QRect buttonRect(int i) const;
    int buttonAt(const QPoint& pos) const;
    int textHeight(const QString& text, const QFont& font) const;
    void finish(Result result);

    QString m_title, m_body;
    QVector<Button> m_buttons;
    bool m_danger = true;
    std::function<void()> m_onConfirm;
    QPropertyAnimation* m_anim = nullptr;
    qreal m_progress = 1.0;
    bool m_closing = false;
    Result m_result = Cancelled;
    bool m_dark = false;
    int m_hover = -1;
};

} // namespace finily
