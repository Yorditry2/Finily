#pragma once

#include <QGraphicsEffect>

#include <functional>

class QWidget;

namespace finily {

// Muestra el widget entero con la entrada común (fundido y un pelo de tamaño). Apagado, no cuesta nada.
class EntryEffect : public QGraphicsEffect {
public:
    explicit EntryEffect(QWidget* widget);
    void setProgress(qreal progress);

protected:
    void draw(QPainter* painter) override;

private:
    qreal m_progress = 1.0;
};

// Entrada de un panel hecho de widgets, ya colocado y visible. «step» acompaña, p. ej., al velo de detrás.
void playEntry(QWidget* widget, std::function<void(qreal)> step = {});
// Salida de una ventana: deja una foto que se apaga, y el widget puede ocultarse ya.
void playExit(QWidget* widget);

} // namespace finily
