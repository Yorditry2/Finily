#include "GpuCanvasSurface.h"

#include "core/Utils.h"

#include <QtGlobal>

#if FINILY_HAS_GPU_CANVAS
#include <QElapsedTimer>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLShaderProgram>
#include <QPainter>
#include <QTimer>
#include <QWindow>
#include <QtMath>

#ifndef GL_UNPACK_ROW_LENGTH
#define GL_UNPACK_ROW_LENGTH 0x0CF2
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#endif

namespace finily {

bool gpuCanvasRequested() {
#if FINILY_HAS_GPU_CANVAS
    const QByteArray env = qgetenv("FINILY_GPU_CANVAS");
    if (!env.isEmpty())
        return env != "0";
    return readAppSetting(QStringLiteral("render/gpuCanvas"), false).toBool();
#else
    return false;
#endif
}

bool gpuCanvasAvailable(QString* reason) {
#if FINILY_HAS_GPU_CANVAS
    auto fail = [reason](const char* why) {
        if (reason)
            *reason = QString::fromLatin1(why);
        return false;
    };
    QOpenGLContext ctx;
    if (!ctx.create())
        return fail("no se pudo crear un contexto OpenGL");
    QOffscreenSurface surface;
    surface.setFormat(ctx.format());
    surface.create();
    if (!surface.isValid())
        return fail("no se pudo crear una superficie OpenGL fuera de pantalla");
    if (!ctx.makeCurrent(&surface))
        return fail("no se pudo activar el contexto OpenGL");
    ctx.doneCurrent();
    return true;
#else
    if (reason)
        *reason = QStringLiteral("compilado sin soporte de lienzo GPU");
    return false;
#endif
}

#if FINILY_HAS_GPU_CANVAS

namespace {

const char* kVertexShader = R"(
attribute highp vec2 aPos;
attribute highp vec2 aUv;
varying highp vec2 vUv;
void main() {
    vUv = aUv;
    gl_Position = vec4(aPos, 0.0, 1.0);
}
)";

// QImage::Format_ARGB32_Premultiplied se sube tal cual como bytes RGBA: se reordena aquí
// (sirve igual en GL de escritorio y GLES, sin depender de GL_BGRA).
#if Q_BYTE_ORDER == Q_BIG_ENDIAN
const char* kFragmentShader = R"(
varying highp vec2 vUv;
uniform sampler2D uTex;
void main() {
    gl_FragColor = texture2D(uTex, vUv).gbar;
}
)";
#else
const char* kFragmentShader = R"(
varying highp vec2 vUv;
uniform sampler2D uTex;
void main() {
    gl_FragColor = texture2D(uTex, vUv).bgra;
}
)";
#endif

} // namespace

GpuCanvasSurface::GpuCanvasSurface(ComposeFn compose, FastViewFn fastView, QWidget* parent)
    : QOpenGLWidget(parent)
    , m_compose(std::move(compose))
    , m_fastView(std::move(fastView)) {
    // El lienzo (padre) recibe ratón, tableta, táctil y rueda: childAt() salta este hijo.
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
    setAcceptDrops(false);
    setUpdateBehavior(QOpenGLWidget::NoPartialUpdate);
    const QByteArray swap = qgetenv("FINILY_GPU_SWAP_INTERVAL");
    if (!swap.isEmpty()) {
        QSurfaceFormat fmt = format();
        fmt.setSwapInterval(swap.toInt());
        setFormat(fmt);
    }
    // Si la superficie nunca llega a pintar un cuadro estando expuesta (sin contexto, sin
    // FBO o plataforma sin composición RHI, p. ej. offscreen), se avisa al dueño.
    // Éxito = la ventana llegó a presentar un cuadro con esta superficie (frameSwapped).
    connect(this, &QOpenGLWidget::frameSwapped, this, [this] { m_presented = true; });
    QTimer::singleShot(0, this, [this] {
        auto* check = new QTimer(this);
        check->setInterval(250);
        connect(check, &QTimer::timeout, this, [this, check] {
            if (m_failed || m_presented) {
                check->stop();
                check->deleteLater();
                return;
            }
            // Solo cuenta mientras la superficie está realmente expuesta en pantalla.
            const QWindow* win = window() ? window()->windowHandle() : nullptr;
            if (isVisible() && win && win->isExposed() && ++m_initWaitTicks >= 12) {
                check->stop();
                check->deleteLater();
                m_failed = true;
                qWarning().noquote() << "[gpu-canvas] la superficie OpenGL no llegó a pintar"
                                        " ningún cuadro - se vuelve al lienzo raster";
                emit failed(QStringLiteral("la superficie OpenGL no pinta en esta plataforma"));
            }
        });
        check->start();
    });
}

GpuCanvasSurface::~GpuCanvasSurface() {
    releaseGl();
}

void GpuCanvasSurface::releaseGl() {
    if (!m_program && !m_vbo && !m_frameTex && !m_staticTex)
        return;
    if (!context() || !isValid())
        return;
    makeCurrent();
    if (m_frameTex)
        glDeleteTextures(1, &m_frameTex);
    if (m_staticTex)
        glDeleteTextures(1, &m_staticTex);
    if (m_vbo)
        glDeleteBuffers(1, &m_vbo);
    delete m_program;
    m_program = nullptr;
    m_frameTex = m_staticTex = m_vbo = 0;
    m_frameTexSize = m_staticTexSize = {};
    m_staticGeneration = ~quint64(0);
    m_frameStale = true;
    doneCurrent();
}

void GpuCanvasSurface::requestRepaint(const QRegion& logical) {
    if (logical.isEmpty())
        return;
    m_pendingDirty += logical;
    update();
}

void GpuCanvasSurface::requestFullRepaint() {
    m_frameStale = true;
    update();
}

void GpuCanvasSurface::initializeGL() {
    QOpenGLContext* ctx = context();
    auto fail = [this](const QString& why) {
        m_failed = true;
        qWarning().noquote() << "[gpu-canvas]" << why << "- se vuelve al lienzo raster";
        QMetaObject::invokeMethod(this, [this, why] { emit failed(why); }, Qt::QueuedConnection);
    };
    if (!ctx || !ctx->isValid()) {
        fail(QStringLiteral("contexto OpenGL inválido"));
        return;
    }
    initializeOpenGLFunctions();
    // El contexto puede destruirse y recrearse (cambio de ventana/pantalla).
    connect(ctx, &QOpenGLContext::aboutToBeDestroyed, this, &GpuCanvasSurface::releaseGl,
            Qt::UniqueConnection);
    m_rowLength = !ctx->isOpenGLES() || ctx->format().majorVersion() >= 3
        || ctx->hasExtension(QByteArrayLiteral("GL_EXT_unpack_subimage"));

    m_program = new QOpenGLShaderProgram;
    if (!m_program->addShaderFromSourceCode(QOpenGLShader::Vertex, kVertexShader)
        || !m_program->addShaderFromSourceCode(QOpenGLShader::Fragment, kFragmentShader)
        || !m_program->link()) {
        const QString log = m_program->log();
        delete m_program;
        m_program = nullptr;
        fail(QStringLiteral("no compiló el shader del lienzo: %1").arg(log));
        return;
    }
    glGenBuffers(1, &m_vbo);

    const auto* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const auto* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    m_glDescription = QStringLiteral("%1 | %2 | swapInterval %3")
                          .arg(QString::fromLatin1(renderer ? renderer : "?"),
                               QString::fromLatin1(version ? version : "?"))
                          .arg(ctx->format().swapInterval());
    qInfo().noquote() << "[gpu-canvas] backend GPU activo:" << m_glDescription;
    m_frameStale = true;
}

void GpuCanvasSurface::resizeGL(int, int) {
    m_frameStale = true;
}

void GpuCanvasSurface::ensureTexture(unsigned& tex, QSize& texSize, const QSize& size, bool linear) {
    if (tex && texSize == size)
        return;
    if (!tex)
        glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    const GLint filter = linear ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size.width(), size.height(), 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, nullptr);
    texSize = size;
}

void GpuCanvasSurface::uploadRect(unsigned tex, const QImage& img, const QRect& pixelRect) {
    const QRect r = pixelRect.intersected(img.rect());
    if (r.isEmpty())
        return;
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (m_rowLength) {
        glPixelStorei(GL_UNPACK_ROW_LENGTH, GLint(img.bytesPerLine() / 4));
        glTexSubImage2D(GL_TEXTURE_2D, 0, r.x(), r.y(), r.width(), r.height(), GL_RGBA,
                        GL_UNSIGNED_BYTE, img.constScanLine(r.y()) + r.x() * 4);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    } else {
        const QImage sub = img.copy(r); // filas contiguas (32 bpp: sin relleno)
        glTexSubImage2D(GL_TEXTURE_2D, 0, r.x(), r.y(), r.width(), r.height(), GL_RGBA,
                        GL_UNSIGNED_BYTE, sub.constBits());
    }
}

void GpuCanvasSurface::drawQuad(unsigned tex, const QRectF& r, const QSize& target, bool) {
    if (!m_program || target.isEmpty())
        return;
    const float w = float(target.width());
    const float h = float(target.height());
    const float x0 = float(2.0 * r.left() / w - 1.0);
    const float x1 = float(2.0 * r.right() / w - 1.0);
    const float y0 = float(1.0 - 2.0 * r.top() / h);
    const float y1 = float(1.0 - 2.0 * r.bottom() / h);
    const GLfloat verts[] = {
        x0, y0, 0.f, 0.f,
        x1, y0, 1.f, 0.f,
        x0, y1, 0.f, 1.f,
        x1, y1, 1.f, 1.f,
    };
    m_program->bind();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    m_program->setUniformValue("uTex", 0);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STREAM_DRAW);
    const int pos = m_program->attributeLocation("aPos");
    const int uv = m_program->attributeLocation("aUv");
    glEnableVertexAttribArray(GLuint(pos));
    glEnableVertexAttribArray(GLuint(uv));
    glVertexAttribPointer(GLuint(pos), 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), nullptr);
    glVertexAttribPointer(GLuint(uv), 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                          reinterpret_cast<const void*>(2 * sizeof(GLfloat)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(GLuint(pos));
    glDisableVertexAttribArray(GLuint(uv));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    m_program->release();
}

void GpuCanvasSurface::paintGL() {
    if (m_failed || !m_program)
        return;
    GLint viewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_VIEWPORT, viewport);
    const QSize target(viewport[2], viewport[3]);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    const double dpr = devicePixelRatioF();

    FastView fv;
    if (m_fastView && m_fastView(fv) && fv.image && !fv.image->isNull()) {
        const bool fresh = m_staticTexSize != fv.image->size() || !m_staticTex;
        ensureTexture(m_staticTex, m_staticTexSize, fv.image->size(), true);
        if (fresh || fv.generation != m_staticGeneration) {
            uploadRect(m_staticTex, *fv.image, fv.image->rect());
            m_staticGeneration = fv.generation;
        }
        const QColor c = fv.clearColor.toRgb();
        glClearColor(GLfloat(c.redF()), GLfloat(c.greenF()), GLfloat(c.blueF()), 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        // Misma transformación que el camino raster: traslación lógica + escala, en píxeles.
        const QRectF pixelRect(fv.offset * dpr, QSizeF(fv.image->size()) * fv.scale);
        drawQuad(m_staticTex, pixelRect, target, true);
        m_frameStale = true; // el espejo CPU ya no coincide con la vista
        return;
    }

    const QSize px(qCeil(width() * dpr), qCeil(height() * dpr));
    if (px.isEmpty())
        return;
    if (m_frame.size() != px || m_frame.devicePixelRatio() != dpr) {
        m_frame = QImage(px, QImage::Format_ARGB32_Premultiplied);
        m_frame.setDevicePixelRatio(dpr);
        m_frameStale = true;
    }
    const bool texFresh = !m_frameTex || m_frameTexSize != px;
    ensureTexture(m_frameTex, m_frameTexSize, px, false);
    if (texFresh)
        m_frameStale = true;

    const QRegion dirty = m_frameStale ? QRegion(rect()) : m_pendingDirty.intersected(rect());
    m_pendingDirty = {};
    if (!dirty.isEmpty()) {
        {
            QPainter p(&m_frame);
            p.setClipRegion(dirty);
            m_compose(p, dirty.boundingRect());
        }
        QElapsedTimer t;
        t.start();
        if (m_frameStale) {
            uploadRect(m_frameTex, m_frame, m_frame.rect());
        } else {
            for (const QRect& r : dirty) {
                const QRect pr = QRectF(r.x() * dpr, r.y() * dpr, r.width() * dpr, r.height() * dpr)
                                     .toAlignedRect();
                uploadRect(m_frameTex, m_frame, pr);
            }
        }
        m_lastUploadMs = double(t.nsecsElapsed()) / 1.0e6;
        m_frameStale = false;
    }
    drawQuad(m_frameTex, QRectF(QPointF(0, 0), QSizeF(px)), target, false);
}

#endif

} // namespace finily
