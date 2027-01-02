#include "ui/AudienceView.h"

#include "engine/PdfPageCache.h"
#include "ui/CanvasWidget.h"
#include "ui/PointerLibrary.h"

#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QScreen>
#include <QTabletEvent>
#include <QThreadPool>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {

// Hyprland deja de refrescar lo que no está a la vista, y en Meet se quedaba congelada. Por eso allí la ventana
// nace oculta (regla) y enseguida se coloca con un solo píxel dentro de la pantalla, fijada en todos los espacios:
// así nunca cuenta como oculta y tampoco estorba. En otros escritorios, o sin Hyprland con Lua, es una ventana normal.
bool hyprland(const QString& lua) {
    if (!qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE") || !QGuiApplication::platformName().startsWith(QLatin1String("wayland")))
        return false;
    QProcess hyprctl;
    hyprctl.start(QStringLiteral("hyprctl"), {QStringLiteral("eval"), lua});
    if (!hyprctl.waitForFinished(800)) {
        hyprctl.kill();
        hyprctl.waitForFinished(100);
        return false;
    }
    return hyprctl.exitStatus() == QProcess::NormalExit && hyprctl.exitCode() == 0;
}

bool openHidden(const QString& title) {
    return hyprland(QStringLiteral(
        "hl.window_rule({ name = 'finily-ventana-alumnos', match = { title = '^%1$' }, render_unfocused = true, float = true, "
        "size = {1920, 1080}, workspace = 'special:alumnos silent', no_initial_focus = true, no_focus = true, no_anim = true }) "
        "hl.config({ misc = { render_unfocused_fps = 30 } })").arg(title));
}

// Falla mientras la ventana no exista todavía (no bloquea el hilo de interfaz).
void parkAtCornerAsync(QObject* owner, const QString& title, QPoint corner, QTimer* timer, int* tries) {
    if (!qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE")
        || !QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
        timer->deleteLater();
        return;
    }
    if (owner->property("_finilyParkInFlight").toBool())
        return;
    const QString lua = QStringLiteral(
        "local w = 'title:^%1$' if not hl.get_window(w) then error('aun no') end "
        "hl.dispatch(hl.dsp.window.move({ workspace = tostring(hl.get_active_workspace().id), follow = false, window = w })) "
        "hl.dispatch(hl.dsp.window.move({ x = %2, y = %3, window = w })) "
        "hl.dispatch(hl.dsp.window.pin({ action = 'on', window = w }))").arg(title).arg(corner.x()).arg(corner.y());
    auto* proc = new QProcess(owner);
    owner->setProperty("_finilyParkInFlight", true);
    QObject::connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), owner,
                     [owner, proc, timer, tries](int code, QProcess::ExitStatus status) {
                         owner->setProperty("_finilyParkInFlight", false);
                         proc->deleteLater();
                         const bool ok = (status == QProcess::NormalExit && code == 0);
                         if (ok || ++(*tries) >= 30) {
                             if (timer) {
                                 timer->stop();
                                 timer->deleteLater();
                             }
                         }
                     });
    QObject::connect(proc, &QProcess::errorOccurred, owner,
                     [owner, proc, timer, tries](QProcess::ProcessError) {
                         owner->setProperty("_finilyParkInFlight", false);
                         proc->deleteLater();
                         if (++(*tries) >= 30 && timer) {
                             timer->stop();
                             timer->deleteLater();
                         }
                     });
    proc->start(QStringLiteral("hyprctl"), {QStringLiteral("eval"), lua});
}

} // namespace

AudienceView::AudienceView(CanvasWidget* canvas, QWidget* bars)
    : QWidget(nullptr, Qt::Window), m_canvas(canvas), m_bars(bars) {
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_QuitOnClose, false);
    setWindowTitle(tr("Alumnos — Finily")); // acabado en el nombre del programa: si no, Qt lo añade y la regla no la reconoce
    m_rebuild.setSingleShot(true);
    connect(&m_rebuild, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    connect(canvas, &CanvasWidget::contentRepainted, this, &AudienceView::refresh);
    connect(canvas, &QObject::destroyed, this, &QWidget::close);
    // Al desconectar el proyector, Qt pasaría esta ventana encima de la del profesor.
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this](QScreen* gone) {
        if (isFullScreen() && (!m_screen || m_screen == gone))
            close();
    });
    connect(canvas, &CanvasWidget::stepShown, this, &AudienceView::startWriting);
    connect(canvas, &CanvasWidget::stepFocused, this, qOverload<>(&QWidget::update));
    connect(canvas, &CanvasWidget::audienceZoomChanged, this, &AudienceView::startZoom);
    connect(canvas, &CanvasWidget::stepsChanged, this, &AudienceView::stepsChanged);
    m_frames.setInterval(16);
    connect(&m_frames, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    canvas->setAudienceWatching(true);
    // En toda la aplicación: con el lápiz, el lienzo no se entera de que pasó a las barras.
    qApp->installEventFilter(this);
    m_fade.setInterval(16);
    connect(&m_fade, &QTimer::timeout, this, [this] {
        constexpr double kStep = 0.1; // de lleno a nada en unos 160 ms
        m_opacity += std::clamp(m_opacityTarget - m_opacity, -kStep, kStep);
        if (std::abs(m_opacityTarget - m_opacity) < 1e-6) {
            m_opacity = m_opacityTarget;
            m_fade.stop();
        }
        updatePointer();
    });
}

QScreen* AudienceView::screenFor(const QWidget* teacher) {
    const QScreen* own = teacher ? teacher->screen() : QGuiApplication::primaryScreen();
    for (QScreen* s : QGuiApplication::screens())
        if (s != own && own && !s->geometry().intersects(own->geometry()))
            return s;
    return nullptr;
}

void AudienceView::showOn(QScreen* screen) {
    m_screen = screen;
    setWindowTitle(tr("Pantalla de los alumnos — Finily")); // otro nombre: aquí no va la regla de showAsWindow
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    setCursor(Qt::BlankCursor);
    setScreen(screen);
    setGeometry(screen->geometry());
    showFullScreen();
}

void AudienceView::showAsWindow(QWidget* teacher) {
    const QRect room = teacher->screen()->availableGeometry();
    resize(QSize(1920, 1080).scaled(QSize(1920, 1080).boundedTo(room.size() * 0.9), Qt::KeepAspectRatio));
    move(room.center() - rect().center());
    if (openHidden(windowTitle())) {
        setFixedSize(1920, 1080); // si cambia de tamaño mientras se comparte, la transmisión se queda clavada
        auto* park = new QTimer(this);
        auto tries = std::make_shared<int>(0);
        connect(park, &QTimer::timeout, this, [this, park, tries, corner = teacher->screen()->geometry().bottomRight()]() {
            parkAtCornerAsync(this, windowTitle(), corner, park, tries.get());
        });
        park->start(100);
    }
    show();
    lower();
    teacher->raise();
    teacher->activateWindow();
}

void AudienceView::closeEvent(QCloseEvent* event) {
    m_rebuild.stop();
    m_fade.stop();
    m_frames.stop();
    m_backdrop = {};
    m_pdf = {};
    m_pdfKey = {};
    m_pdfWanted = {};
    m_frozen = {};
    m_markLayer = {};
    m_zoom.reset();
    qApp->removeEventFilter(this);
    if (m_canvas) {
        m_canvas->disconnect(this);
        m_canvas->setAudienceWatching(false);
    }
    emit closed();
    QWidget::closeEvent(event);
}

void AudienceView::hideEvent(QHideEvent* event) {
    m_backdrop = {};
    m_pdf = {};
    m_pdfKey = {};
    m_pdfWanted = {};
    m_frozen = {};
    m_markLayer = {};
    m_zoom.reset();
    QWidget::hideEvent(event);
}

void AudienceView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    m_zoom.reset();
    if (m_canvas && height() > 0)
        m_canvas->setAudienceAspect(double(width()) / height());
}

// Lo que el profesor acercó o la hoja entera; en una pizarra infinita, lo que ve el profesor, ampliado hasta llenar la pantalla.
QRectF AudienceView::worldRect() const {
    if (const QRectF zoom = m_canvas->audienceZoom(); !zoom.isEmpty())
        return zoom;
    QRectF world = m_canvas->settledSheetWorldRect();
    if (world.isEmpty() || m_canvas->hasFiniteSheet() || height() <= 0)
        return world;
    const double aspect = double(width()) / height();
    const QPointF center = world.center();
    if (world.width() < world.height() * aspect)
        world.setWidth(world.height() * aspect);
    else
        world.setHeight(world.width() / aspect);
    world.moveCenter(center);
    return world;
}

QRectF AudienceView::targetRect(const QRectF& world) const {
    QRectF target(QPointF(), world.size().scaled(QSizeF(size()), Qt::KeepAspectRatio));
    target.moveCenter(QRectF(rect()).center());
    return target;
}

double AudienceView::zoomProgress() const {
    return m_zoom ? std::min(1.0, double(m_zoom->since.elapsed()) / m_zoom->path.ms()) : 1.0;
}

QRectF AudienceView::shownWorld() const {
    return m_zoom ? m_zoom->path.at(zoomProgress()) : m_key.world;
}

void AudienceView::startZoom() {
    m_dirty = true; // al soltar el marco se pide la página de PDF a su tamaño
    if (isFrozen() || m_backdrop.isNull() || m_key.page != m_canvas->currentPageIndex())
        return;
    Zoom zoom{m_backdrop, m_key.world, CameraTravel(shownWorld(), worldRect()), {}, {}, {}};
    if (m_canvas->hasFiniteSheet())
        zoom.path.keepInside(m_canvas->currentSheetWorldRect());
    const double nearest = std::min(shownWorld().width(), worldRect().width());
    m_zoom.reset();
    rebuildBackdrop();
    const QRectF covered = zoom.path.covered();
    const double slack = covered.width() * 0.002;
    const auto holds = [&](const QRectF& r) { return r.adjusted(-slack, -slack, slack, slack).contains(covered); };
    if (!holds(zoom.fromWorld) && !holds(m_key.world)) {
        zoom.wideWorld = covered;
        zoom.wide = renderWide(covered, nearest);
    }
    zoom.since.start(); // con todo ya dibujado: el arranque no se salta cuadros
    m_zoom = zoom;
    m_frames.start();
    update();
}

void AudienceView::drawBackdrop(QPainter& p) {
    if (m_zoom && (m_zoom->since.elapsed() > 2000 || zoomProgress() >= 1.0 || m_key.page != m_canvas->currentPageIndex()))
        m_zoom.reset();
    if (!m_zoom) {
        p.drawPixmap(0, 0, m_backdrop);
        return;
    }
    const QRectF world = shownWorld(), target = targetRect(world);
    const double scale = target.width() / world.width(), dpr = devicePixelRatioF(), t = CameraTravel::eased(zoomProgress());
    p.fillRect(rect(), Qt::black);
    p.save();
    p.setClipRect(target);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto draw = [&](const QPixmap& image, const QRectF& covers, double opacity) {
        const QRectF source = targetRect(covers);
        p.setOpacity(opacity);
        p.drawPixmap(QRectF(target.topLeft() + (covers.topLeft() - world.topLeft()) * scale, covers.size() * scale), image,
                     QRectF(source.topLeft() * dpr, source.size() * dpr));
    };
    if (const QPixmap& wide = m_zoom->wide; !wide.isNull()) {
        const QRectF& covers = m_zoom->wideWorld;
        p.drawPixmap(QRectF(target.topLeft() + (covers.topLeft() - world.topLeft()) * scale, covers.size() * scale), wide,
                     QRectF(wide.rect()));
    }
    if (m_key.world.width() < m_zoom->fromWorld.width()) { // debajo la que abarca más
        draw(m_zoom->from, m_zoom->fromWorld, 1.0);
        draw(m_backdrop, m_key.world, t);
    } else {
        draw(m_backdrop, m_key.world, 1.0);
        draw(m_zoom->from, m_zoom->fromWorld, 1.0 - t);
    }
    p.restore();
}

AudienceView::BackdropKey AudienceView::currentKey() const {
    return {m_canvas->contentRevision(), m_canvas->currentPageIndex(), worldRect(), size() * devicePixelRatioF(),
            int(m_canvas->backgroundTemplate()), m_canvas->templateScale(), m_canvas->paperColor().rgba()};
}

bool AudienceView::backdropStale() const {
    return m_dirty || m_builtWhileMoving || m_canvas->isMovingContent() || m_backdrop.isNull() || !(m_key == currentKey());
}

// Lo que se escribe va por encima y es barato. Rehacer el fondo no lo es: se espacia según lo que
// tarde, y mientras tanto queda el cuadro anterior, para no frenar al profesor.
void AudienceView::refresh() {
    if (!m_canvas || !isVisible() || m_rebuild.isActive())
        return;
    const qint64 wait = m_sinceBuild.isValid() ? 2 * m_buildMs - m_sinceBuild.elapsed() : 0;
    if (wait > 0 && backdropStale())
        m_rebuild.start(int(wait));
    else
        update();
}

// Al compartir esta ventana, el cursor del sistema no sale: está sobre la del profesor.
bool AudienceView::eventFilter(QObject* watched, QEvent* event) {
    const bool canvas = watched == m_canvas;
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseMove:
    case QEvent::TabletPress:
    case QEvent::TabletMove:
        if (canvas) {
            if (m_canvas->isDraggingAudienceZoom()) { // mueve su vista, no señala nada
                fadePointer(0.0);
                break;
            }
            const auto* at = static_cast<QSinglePointEvent*>(event);
            movePointer(at->position(), at->buttons() != Qt::NoButton);
        } else if (watched->isWidgetType() && m_canvas) { // una barra; no lo de dentro del lienzo ni la ventana que lo lleva
            auto* widget = static_cast<QWidget*>(watched);
            if (!m_canvas->isAncestorOf(widget) && !widget->isAncestorOf(m_canvas))
                fadePointer(0.0);
        }
        break;
    case QEvent::CursorChange:
        if (canvas)
            updatePointer();
        break;
    case QEvent::Leave:
        if (canvas)
            fadePointer(0.0);
        break;
    case QEvent::TabletLeaveProximity: // levantó el lápiz de la tableta
        fadePointer(0.0);
        break;
    default:
        break;
    }
    return QWidget::eventFilter(watched, event);
}

QPointF AudienceView::pointerTip() const {
    const QRectF shown = shownWorld(), target = targetRect(shown);
    const QPointF world = m_canvas->screenToWorld(*m_pointer) - shown.topLeft();
    return target.topLeft() + world * (target.width() / shown.width());
}

// Se apaga poco a poco al acercarse a las barras. Escribiendo o arrastrando no: ahí se mira el lápiz.
double AudienceView::opacityNearBars(const QPointF& onCanvas) const {
    constexpr double kGone = 10.0, kFull = 60.0;
    if (!m_bars || !m_bars->isVisible())
        return 1.0;
    const QPointF at = m_bars->mapFromGlobal(m_canvas->mapToGlobal(onCanvas));
    double nearest = kFull;
    for (const QRect& r : m_bars->mask()) {
        const double dx = std::max({r.left() - at.x(), at.x() - r.right(), 0.0});
        const double dy = std::max({r.top() - at.y(), at.y() - r.bottom(), 0.0});
        nearest = std::min(nearest, std::hypot(dx, dy));
    }
    return std::clamp((nearest - kGone) / (kFull - kGone), 0.0, 1.0);
}

void AudienceView::movePointer(const QPointF& onCanvas, bool pressed) {
    m_pointer = onCanvas;
    fadePointer(pressed ? 1.0 : opacityNearBars(onCanvas));
    updatePointer();
}

void AudienceView::fadePointer(double target) {
    m_opacityTarget = target;
    if (m_opacity != target && !m_fade.isActive())
        m_fade.start();
}

void AudienceView::updatePointer() {
    const QRect before = m_pointerRect;
    m_pointerRect = {};
    if (m_canvas && m_pointer && !m_key.world.isEmpty()) {
        const double scale = targetRect(shownWorld()).width() / shownWorld().width();
        const double reach = std::max(72.0, m_canvas->eraserSize() * scale / 2.0 + 4.0);
        m_pointerRect = QRectF(pointerTip() - QPointF(reach, reach), QSizeF(2 * reach, 2 * reach)).toAlignedRect();
    }
    if (!m_rebuild.isActive())
        update(before.united(m_pointerRect));
}

void AudienceView::drawPointer(QPainter& p) const {
    if (!m_pointer || m_opacity <= 0.0 || m_key.world.isEmpty())
        return;
    const QCursor cursor = m_canvas->cursor();
    p.save();
    p.setOpacity(m_opacity);
    p.translate(pointerTip());
    if (const QPixmap drawn = cursor.pixmap(); !drawn.isNull()) {
        p.drawPixmap(-cursor.hotSpot(), drawn);
    }
    if (cursor.shape() == Qt::BlankCursor || m_canvas->tool() == ToolType::Eraser) {
        const double radius = m_canvas->eraserSize() * targetRect(shownWorld()).width() / shownWorld().width() / 2.0;
        p.setPen(QPen(kMarkBlue, 1.3));
        p.drawEllipse(QPointF(), radius, radius);
    } else if (cursor.pixmap().isNull()) {
        const bool dark = m_canvas->isCurrentSheetDark();
        paintPointer(p, cursor.shape() == Qt::CrossCursor ? PointerStyle::Cross : PointerStyle::Arrow,
                     dark ? Qt::white : Qt::black, dark);
    }
    p.restore();
}

// Por toda la hoja son decenas de letreros: se dibujan una vez y luego solo se copian.
void AudienceView::drawMark(QPainter& p, const QRectF& target) {
    const Watermark mark = watermark(WatermarkPlace::Audience);
    const bool dark = m_canvas->isCurrentSheetDark();
    if (!mark.isVisible() || !mark.repeated) {
        m_markLayer = {};
        drawWatermark(p, target, dark, mark);
        return;
    }
    const double dpr = devicePixelRatioF();
    const QSize pixels = (target.size() * dpr).toSize();
    if (m_markLayer.size() != pixels || !(m_markShown == mark) || m_markDark != dark) {
        m_markLayer = QPixmap(pixels);
        m_markLayer.setDevicePixelRatio(dpr);
        m_markLayer.fill(Qt::transparent);
        QPainter layer(&m_markLayer);
        drawWatermark(layer, QRectF(QPointF(), target.size()), dark, mark);
        m_markShown = mark;
        m_markDark = dark;
    }
    p.drawPixmap(target.topLeft(), m_markLayer);
}

void AudienceView::rebuildBackdrop() {
    QElapsedTimer cost;
    cost.start();
    const double dpr = devicePixelRatioF();
    m_key = currentKey();
    m_dirty = false;
    m_builtWhileMoving = m_canvas->isMovingContent();
    if (m_backdrop.size() != m_key.pixels)
        m_backdrop = QPixmap(m_key.pixels);
    m_backdrop.setDevicePixelRatio(dpr);
    m_backdrop.fill(Qt::black);
    QPainter p(&m_backdrop);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    m_pdfUsedInRebuild = false;
    renderWorld(p, m_key.world, targetRect(m_key.world));
    if (!m_pdfUsedInRebuild && !m_pdf.isNull()) {
        m_pdf = {};
        m_pdfKey = {};
        m_pdfWanted = {};
    }
    m_buildMs = cost.elapsed();
    m_sinceBuild.start();
}

void AudienceView::renderWorld(QPainter& p, const QRectF& world, const QRectF& target) {
    m_canvas->renderWorldRegion(p, world, target, false,
                                [this](QPainter& painter, const ImageItem& page) { return drawPdf(painter, page); },
                                [this](int step) { return m_canvas->isStepPending(step) || isWriting(step); });
}

// Lo que se ve de paso entre dos partes lejanas. Se dibuja una vez, tan nítido como lo más acercado (`nearest`) o, si
// saldría enorme, el doble de la pantalla: en movimiento no se nota.
QPixmap AudienceView::renderWide(const QRectF& world, double nearest) {
    const QSizeF screen = QSizeF(size()) * devicePixelRatioF();
    const double most = 2.0 * std::min(screen.width() / world.width(), screen.height() / world.height());
    const QSize pixels = (world.size() * std::min(screen.width() / nearest, most)).toSize().expandedTo({1, 1});
    QPixmap wide(pixels);
    wide.fill(Qt::black);
    QPainter p(&wide);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    m_passing = true;
    renderWorld(p, world, QRectF(QPointF(), QSizeF(pixels)));
    m_passing = false;
    return wide;
}

// La caché de PDF guarda un solo tamaño por página: si esta pantalla pidiera el suyo, las dos se
// lo quitarían sin parar. Aquí se guarda aparte la página que se está viendo.
bool AudienceView::drawPdf(QPainter& p, const ImageItem& page) {
    if (page.pdfSourcePath.isEmpty() || page.pdfPageIndex < 0)
        return false;
    m_pdfUsedInRebuild = true;
    QSizeF shown = p.deviceTransform().mapRect(page.rect).size();
    constexpr double kMaxPixels = 24e6; // con la hoja muy acercada, la página entera pesaría cientos de megas
    if (const double pixels = shown.width() * shown.height(); pixels > kMaxPixels)
        shown *= std::sqrt(kMaxPixels / pixels);
    const PdfKey key{page.pdfSourcePath, page.pdfPageIndex,
                     QSize(std::max(1, int(std::lround(shown.width()))), std::max(1, int(std::lround(shown.height()))))};
    if (m_pdfKey == key && !m_pdf.isNull()) {
        p.drawImage(page.rect, m_pdf);
        return true;
    }
    if ((m_passing || m_canvas->isDraggingAudienceZoom()) && !m_pdf.isNull() && m_pdfKey.path == key.path && m_pdfKey.page == key.page) {
        p.drawImage(page.rect, m_pdf); // a medio agrandar no se pide una nueva en cada cuadro
        return true;
    }
    if (!m_passing && !(m_pdfWanted == key)) {
        m_pdfWanted = key;
        QThreadPool::globalInstance()->start([key, view = QPointer<AudienceView>(this)] {
            const QImage image = PdfPageCache::renderSync(key.path, key.page, key.pixels);
            if (QCoreApplication* app = QCoreApplication::instance()) {
                QMetaObject::invokeMethod(app, [key, view, image] {
                    if (!view || !(view->m_pdfWanted == key) || image.isNull())
                        return;
                    view->m_pdf = image;
                    view->m_pdfKey = key;
                    view->m_dirty = true;
                    view->update();
                }, Qt::QueuedConnection);
            }
        });
    }
    // Mientras llega la nítida, la vista previa.
    const QImage overview = PdfPageCache::instance().cachedOverview(page.pdfSourcePath, page.pdfPageIndex);
    p.drawImage(page.rect, overview.isNull() ? page.image : overview);
    return true;
}

void AudienceView::startWriting(int step) {
    if (isFrozen())
        return;
    m_writing.clear(); // lo que estuviera a medias queda ya entero; si se repite, empieza otra vez
    m_writingPage = m_canvas->currentPageIndex();
    m_dirty = true; // el fondo gana lo terminado y pierde lo que se repite
    Writing w{step, {}, m_zoom ? std::max<qint64>(0, qint64(m_zoom->path.ms()) - m_zoom->since.elapsed()) : 0};
    w.since.start();
    m_writing.append(w);
    m_frames.start();
}

bool AudienceView::isWriting(int step) const {
    return m_writingPage == m_canvas->currentPageIndex()
        && std::any_of(m_writing.cbegin(), m_writing.cend(), [step](const Writing& w) { return w.step == step; });
}

void AudienceView::stepsChanged() {
    m_writing.clear();
    if (!m_zoom)
        m_frames.stop();
    m_dirty = true;
    refresh();
}

void AudienceView::setFrozen(bool frozen) {
    if (!m_canvas || frozen == isFrozen())
        return;
    stepsChanged();
    if (frozen) {
        m_opacity = m_opacityTarget = 0.0; // el puntero no se queda clavado en la imagen
        m_frozen = grab();
    } else {
        m_frozen = {};
    }
    m_zoom.reset();
    m_canvas->setAudienceFrozen(frozen);
    update();
}

void AudienceView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    if (isFrozen()) {
        QRectF shown(QPointF(), m_frozen.deviceIndependentSize().scaled(QSizeF(size()), Qt::KeepAspectRatio));
        shown.moveCenter(QRectF(rect()).center());
        p.fillRect(rect(), Qt::black);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawPixmap(shown, m_frozen, QRectF(m_frozen.rect()));
        return;
    }
    if (!m_canvas) {
        p.fillRect(rect(), Qt::black);
        return;
    }
    if (m_writingPage != m_canvas->currentPageIndex())
        m_writing.clear();
    if (backdropStale())
        rebuildBackdrop();
    drawBackdrop(p);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const QRectF world = shownWorld(), target = targetRect(world);
    const auto finished = m_writing.removeIf([&](const Writing& w) {
        return m_canvas->renderStep(p, world, target, w.step, w.since.elapsed() - w.waitMs);
    });
    if (finished > 0)
        m_dirty = true; // el próximo cuadro ya lo lleva en el fondo
    if (m_writing.isEmpty() && !m_zoom && m_frames.isActive() && finished == 0)
        m_frames.stop();
    if (!m_canvas->isStepPending(m_canvas->focusedStep()))
        m_canvas->renderFocusedStep(p, world, target);
    m_canvas->renderWorldActiveOverlay(p, world, target);
    drawMark(p, target);
    m_canvas->renderWorldLaser(p, world, target);
    drawPointer(p);
}

} // namespace finily
