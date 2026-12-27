#pragma once

#include "ui/editor/EditorTheme.h"

#include <QElapsedTimer>
#include <QPolygonF>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

namespace finily {

// Lo primero que se ve al abrir Finily en una tableta nueva: cinco pantallas que se dibujan solas y
// enseñan el lápiz y los dedos. Sale una sola vez.
class WelcomeScreen : public QWidget {
    Q_OBJECT

public:
    explicit WelcomeScreen(bool dark, QWidget* parent);

    static bool pending();
    bool goBack(); // el gesto Atrás; false en la primera pantalla
    void showPage(int page);

signals:
    void themeChosen(bool dark);
    void finished();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // siempre del tamaño de la ventana
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;

private:
    // Un trazo ya medido, para dibujarlo por tramos como si lo escribiera alguien.
    struct Ink {
        QVector<QPolygonF> runs; // tramos sin levantar el lápiz
        qreal length = 0.0;
    };
    static Ink inkThrough(const QVector<QPolygonF>& points);
    QPointF drawInk(QPainter& p, const Ink& ink, qreal from, qreal to) const; // devuelve dónde quedó la punta

    void finish();
    void layoutPage();
    qreal seconds() const { return qreal(m_clock.elapsed()) / 1000.0; }
    void paintPage(QPainter& p, int page) const;
    void paintHello(QPainter& p) const;
    void paintPencil(QPainter& p) const;
    void paintFingers(QPainter& p) const;
    void paintShapes(QPainter& p) const;
    void paintThemes(QPainter& p) const;
    void paintStylus(QPainter& p, const QPointF& tip, bool pressed, qreal opacity = 1.0) const;
    void paintFinger(QPainter& p, const QPointF& at, qreal strength) const;
    QRectF themeCard(bool dark) const;

    EditorPalette m_pal;
    bool m_dark;
    int m_page = 0;
    int m_leaving = 0;
    QElapsedTimer m_clock;
    QTimer m_frame;
    QVariantAnimation m_turn; // paso de una pantalla a otra
    QRectF m_stage, m_next, m_skip;
    QPointF m_press;
    Ink m_hello, m_wave;
};

} // namespace finily
