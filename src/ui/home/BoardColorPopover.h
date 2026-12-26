#pragma once

#include <QColor>
#include <QWidget>

namespace finily {

class EditorColorPopover;

// El selector de color del editor, colgado del punto «Otro color» de una hoja del inicio.
// Hermano de la hoja, no hijo: así puede salirse de ella.
class BoardColorPopover : public QWidget {
    Q_OBJECT

public:
    explicit BoardColorPopover(QWidget* parent = nullptr);

    void openAt(const QRect& anchorInParent, const QColor& current, bool dark);
    void setDark(bool dark);

signals:
    void colorChanged(const QColor& color);

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void placeCard();

    EditorColorPopover* m_card = nullptr;
    QRect m_anchor;
};

} // namespace finily
