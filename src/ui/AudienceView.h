#pragma once

#include "core/CameraTravel.h"
#include "engine/Watermark.h"

#include <QElapsedTimer>
#include <QImage>
#include <QPixmap>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <optional>

class QScreen;

namespace finily {

class CanvasWidget;
struct ImageItem;

// Lo que ven los alumnos: la hoja limpia, sin barras ni selección, con el puntero del profesor. Es una ventana normal para
// compartirla en Meet o Zoom o, si hay otra pantalla, la llena entera.
// El lienzo del profesor avisa cada vez que se repinta; aquí solo se copia lo que cambió.
class AudienceView : public QWidget {
    Q_OBJECT

public:
    // `bars`: la capa de barras del profesor; cerca de ellas el puntero se apaga.
    explicit AudienceView(CanvasWidget* canvas, QWidget* bars = nullptr);

    // Una pantalla que no muestre lo mismo que la del profesor; nula si no hay (o si está duplicada).
    static QScreen* screenFor(const QWidget* teacher);
    void showOn(QScreen* screen);
    double pointerOpacity() const { return m_opacity; }
    // En pausa sigue en pantalla lo que había; al quitarla sale el resultado, sin los pasos de en medio.
    void setFrozen(bool frozen);
    bool isFrozen() const { return !m_frozen.isNull(); }
    void showAsWindow(QWidget* teacher); // detrás de la del profesor, para no estorbarle

signals:
    void closed();

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct BackdropKey {
        quint64 revision = 0;
        int page = -1;
        QRectF world;
        QSize pixels;
        int pattern = 0;
        double patternScale = 1.0;
        QRgb paper = 0;
        bool operator==(const BackdropKey&) const = default;
    };
    struct PdfKey {
        QString path;
        int page = -1;
        QSize pixels;
        bool operator==(const PdfKey&) const = default;
    };

    QRectF worldRect() const;
    QRectF targetRect(const QRectF& world) const;
    QRectF shownWorld() const; // lo que se ve en este cuadro, también a medio acercarse
    void startZoom();
    QPixmap renderWide(const QRectF& world, double nearest);
    void renderWorld(QPainter& p, const QRectF& world, const QRectF& target);
    void drawBackdrop(QPainter& p);
    BackdropKey currentKey() const;
    bool backdropStale() const;
    void rebuildBackdrop();
    void refresh();
    QPointF pointerTip() const;
    void movePointer(const QPointF& onCanvas, bool pressed);
    void fadePointer(double target);
    void updatePointer();
    double opacityNearBars(const QPointF& onCanvas) const;
    void drawPointer(QPainter& p) const;
    void drawMark(QPainter& p, const QRectF& target);
    void startWriting(int step);
    bool isWriting(int step) const;
    void stepsChanged();
    bool drawPdf(QPainter& p, const ImageItem& page);

    QPointer<CanvasWidget> m_canvas;
    QPointer<QWidget> m_bars;
    QPointer<QScreen> m_screen;
    QPixmap m_backdrop;
    BackdropKey m_key;
    bool m_dirty = true;
    bool m_builtWhileMoving = false; // tras soltar (o cancelar) un arrastre hay que rehacerlo una vez más
    std::optional<QPointF> m_pointer; // dónde está en el lienzo del profesor
    QRect m_pointerRect;
    double m_opacity = 0.0, m_opacityTarget = 0.0;
    QTimer m_fade;
    QTimer m_rebuild;
    QElapsedTimer m_sinceBuild;
    qint64 m_buildMs = 0;
    // Pasos que se están escribiendo ahora, encima del fondo; al acabar pasan a él.
    struct Writing {
        int step = 0;
        QElapsedTimer since;
        qint64 waitMs = 0; // lo que falta para llegar a la escena
    };
    QVector<Writing> m_writing;
    int m_writingPage = -1;
    QTimer m_frames;
    // Al acercar, del fondo de antes al de ahora sin volver a dibujar la hoja en cada cuadro.
    struct Zoom {
        QPixmap from;
        QRectF fromWorld; // lo que abarca esa imagen
        CameraTravel path;
        QPixmap wide;     // todo el camino, si no cabe en las otras dos
        QRectF wideWorld;
        QElapsedTimer since;
    };
    std::optional<Zoom> m_zoom;
    bool m_passing = false; // dibujando el camino: no se pide el PDF a ese tamaño
    double zoomProgress() const;
    QPixmap m_frozen;
    QPixmap m_markLayer; // la marca por toda la hoja, ya dibujada
    Watermark m_markShown;
    bool m_markDark = false;
    QImage m_pdf;
    PdfKey m_pdfKey, m_pdfWanted;
    bool m_pdfUsedInRebuild = false;
};

} // namespace finily
