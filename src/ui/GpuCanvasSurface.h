#pragma once

// Superficie GPU opcional del lienzo (FINILY_GPU_CANVAS=1 / ajuste "render/gpuCanvas").
//
// La CPU sigue rasterizando EXACTAMENTE igual que el camino raster (mismo QPainter raster,
// misma tinta): el lienzo compone el área sucia en una QImage persistente del tamaño en
// píxeles físicos y la GPU solo recibe ese rectángulo (glTexSubImage2D) y dibuja un quad.
// Durante zoom/pan animado la GPU transforma la textura de la caché estática sin tocar la CPU.
//
// No existe en Android (FINILY_HAS_GPU_CANVAS no se define allí).

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRegion>
#include <QString>

#include <functional>

#if FINILY_HAS_GPU_CANVAS
#include <QOpenGLFunctions>
#include <QOpenGLWidget>

class QOpenGLShaderProgram;
#endif

namespace finily {

// Decide el backend: FINILY_GPU_CANVAS=1/0 manda; si no está, el ajuste "render/gpuCanvas"
// (por defecto apagado). Siempre false en compilaciones sin soporte GPU.
bool gpuCanvasRequested();

// Comprueba (sin crear ninguna ventana) que se puede crear un contexto OpenGL.
// `reason` recibe el motivo del fallo. Siempre false sin soporte GPU.
bool gpuCanvasAvailable(QString* reason = nullptr);

#if FINILY_HAS_GPU_CANVAS

class GpuCanvasSurface : public QOpenGLWidget, protected QOpenGLFunctions {
    Q_OBJECT

public:
    // Vista rápida (zoom/pan animado): la caché estática se dibuja transformada.
    struct FastView {
        const QImage* image = nullptr;   // caché estática (píxeles físicos, ARGB32P)
        quint64 generation = 0;          // cambia cuando cambia el contenido de `image`
        QPointF offset;                  // traslación lógica de la imagen
        double scale = 1.0;              // escala respecto a la caché
        QColor clearColor;               // color de "mesa"/fondo alrededor
    };
    // Compone el área `dirty` (lógica) con `painter` ya recortado; el pintor usa
    // coordenadas lógicas sobre una imagen con devicePixelRatio, igual que un paintEvent.
    using ComposeFn = std::function<void(QPainter& painter, const QRect& dirty)>;
    // Devuelve true y rellena `view` si toca la vista rápida.
    using FastViewFn = std::function<bool(FastView& view)>;

    GpuCanvasSurface(ComposeFn compose, FastViewFn fastView, QWidget* parent);
    ~GpuCanvasSurface() override;

    void requestRepaint(const QRegion& logical);
    void requestFullRepaint();

    bool glFailed() const { return m_failed; }
    double lastUploadMs() const { return m_lastUploadMs; }
    QString glDescription() const { return m_glDescription; }
    const QImage& frameImage() const { return m_frame; }

signals:
    // El contexto GL no se pudo crear o inicializar: el dueño debe volver a raster.
    void failed(const QString& reason);

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;

private:
    void releaseGl();
    void ensureTexture(unsigned& tex, QSize& texSize, const QSize& size, bool linear);
    void uploadRect(unsigned tex, const QImage& img, const QRect& pixelRect);
    void drawQuad(unsigned tex, const QRectF& pixelRect, const QSize& target, bool linear);

    ComposeFn m_compose;
    FastViewFn m_fastView;
    QImage m_frame;           // espejo CPU de lo mostrado (como el backing store raster)
    QRegion m_pendingDirty;   // lógico
    bool m_frameStale = true; // recomponer todo en el próximo cuadro
    bool m_failed = false;
    int m_initWaitTicks = 0;
    bool m_presented = false; // la ventana presentó al menos un cuadro (frameSwapped)
    bool m_rowLength = false; // GL_UNPACK_ROW_LENGTH disponible
    QOpenGLShaderProgram* m_program = nullptr;
    unsigned m_vbo = 0;
    unsigned m_frameTex = 0;
    QSize m_frameTexSize;
    unsigned m_staticTex = 0;
    QSize m_staticTexSize;
    quint64 m_staticGeneration = ~quint64(0);
    double m_lastUploadMs = 0.0;
    QString m_glDescription;
};

#endif

} // namespace finily
