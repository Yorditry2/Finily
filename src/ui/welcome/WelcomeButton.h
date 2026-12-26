#pragma once

#include <QAbstractButton>
#include <QVariantAnimation>

namespace finily::welcome {

class Button final : public QAbstractButton {
public:
    enum class Kind { Arrow, Skip, Primary };
    Button(Kind kind, const QString& text, QWidget* parent);
    QSize sizeHint() const override;
    void setAppearance(double opacity, bool night);

protected:
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void paintEvent(QPaintEvent*) override;

private:
    void animateHover(bool on);

    Kind m_kind;
    QVariantAnimation m_hover;
    double m_opacity = 1;
    bool m_night = false;
    bool m_keyboardFocus = false;
};

} // namespace finily::welcome
