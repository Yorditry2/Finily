#include "ui/editor/EditorMagnifier.h"

#include "core/Utils.h"
#include "ui/CanvasWidget.h"
#include "ui/Motion.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorSheet.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointingDevice>
#include <QRegion>
#include <QTabletEvent>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {
constexpr int kHeaderH = 42;
constexpr double kAutoMarginFraction = 0.78;
constexpr double kAdvanceStepFraction = 0.60;
constexpr double kMinZoom = 1.5;
constexpr double kMaxZoom = 4.5;
constexpr double kZoomStep = 0.5;
constexpr int kFramePad = 6;
constexpr int kHandleH = 18;
constexpr int kHandleW = 48;

bool isInkToolForPalm(ToolType tool) {
    return tool == ToolType::Pen || tool == ToolType::Highlighter || tool == ToolType::Eraser;
}
} // namespace

// Zona de escritura ampliada: mapea eventos de S Pen y ratón directamente al mundo de la hoja.
class MagnifierWritingView : public QWidget {
public:
    explicit MagnifierWritingView(CanvasWidget* canvas, QWidget* parent)
        : QWidget(parent), m_canvas(canvas) {
        setAttribute(Qt::WA_OpaquePaintEvent, false);
        setMouseTracking(true);
    }

    std::function<QRectF()> getWorldRect;
    std::function<bool()> isAutoAdvance;
    std::function<void()> onStrokeStarted;
    std::function<void(double maxWorldX)> onStrokeFinished;

    void applyTheme(bool dark) {
        m_dark = dark;
        update();
    }

protected:
    QPointF localToWorld(const QPointF& local) const {
        const QRectF wr = getWorldRect ? getWorldRect() : QRectF();
        if (wr.isEmpty() || width() <= 0 || height() <= 0)
            return wr.topLeft();
        const double sx = wr.width() / double(width());
        const double sy = wr.height() / double(height());
        return {wr.left() + local.x() * sx, wr.top() + local.y() * sy};
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const QRectF area(rect());
        QPainterPath clip;
        clip.addRoundedRect(area, 12.0, 12.0);
        p.setClipPath(clip);

        const QRectF wr = getWorldRect ? getWorldRect() : QRectF();
        if (m_canvas && !wr.isEmpty())
            m_canvas->renderWorldRegion(p, wr, area);

        if (isAutoAdvance && isAutoAdvance()) {
            const qreal lineX = area.left() + area.width() * kAutoMarginFraction;
            p.fillRect(QRectF(lineX, area.top(), area.right() - lineX, area.height()),
                       QColor(10, 132, 255, m_dark ? 28 : 20));
            QPen dash(QColor(10, 132, 255, m_dark ? 135 : 105), 1.25, Qt::DashLine);
            p.setPen(dash);
            p.drawLine(QPointF(lineX, area.top() + 8.0), QPointF(lineX, area.bottom() - 8.0));
        }

        p.setPen(QPen(m_dark ? QColor(255, 255, 255, 34) : QColor(0, 0, 0, 26), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(clip);
    }

    void tabletEvent(QTabletEvent* event) override {
        if (!m_canvas) {
            event->ignore();
            return;
        }
        const QPointF world = localToWorld(event->position());
        const bool eraser = event->pointingDevice()
            && event->pointingDevice()->pointerType() == QPointingDevice::PointerType::Eraser;
        const quint64 ts = quint64(event->timestamp());
        switch (event->type()) {
        case QEvent::TabletPress:
            m_penActive = true;
            m_strokeMaxX = world.x();
            if (onStrokeStarted)
                onStrokeStarted();
            m_canvas->magnifierPress(world, event->pressure(), event->xTilt(), event->yTilt(), ts,
                                     true, eraser, event->button(), event->modifiers());
            update();
            event->accept();
            return;
        case QEvent::TabletMove:
            if (m_penActive || event->buttons().testFlag(Qt::LeftButton)) {
                m_strokeMaxX = std::max(m_strokeMaxX, world.x());
                m_canvas->magnifierMove(world, event->pressure(), event->xTilt(), event->yTilt(), ts,
                                        true, eraser, event->modifiers());
                update();
            }
            event->accept();
            return;
        case QEvent::TabletRelease:
            if (m_penActive) {
                m_penActive = false;
                m_strokeMaxX = std::max(m_strokeMaxX, world.x());
                m_canvas->magnifierRelease(world, event->modifiers());
                update();
                if (onStrokeFinished)
                    onStrokeFinished(m_strokeMaxX);
            }
            event->accept();
            return;
        default:
            event->ignore();
            return;
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (!m_canvas || m_penActive) {
            event->accept();
            return;
        }
        if (tabletUi() && m_canvas->palmRejectionEnabled() && isInkToolForPalm(m_canvas->tool())) {
            event->accept();
            return;
        }
        if (event->button() != Qt::LeftButton) {
            event->ignore();
            return;
        }
        m_mouseActive = true;
        const QPointF world = localToWorld(event->position());
        m_strokeMaxX = world.x();
        if (onStrokeStarted)
            onStrokeStarted();
        m_canvas->magnifierPress(world, 0.5, 0.0, 0.0, quint64(event->timestamp()),
                                 false, false, Qt::LeftButton, event->modifiers());
        update();
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (!m_canvas || !m_mouseActive || m_penActive) {
            event->accept();
            return;
        }
        const QPointF world = localToWorld(event->position());
        m_strokeMaxX = std::max(m_strokeMaxX, world.x());
        m_canvas->magnifierMove(world, 0.5, 0.0, 0.0, quint64(event->timestamp()),
                                false, false, event->modifiers());
        update();
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (!m_canvas || !m_mouseActive) {
            event->accept();
            return;
        }
        m_mouseActive = false;
        const QPointF world = localToWorld(event->position());
        m_strokeMaxX = std::max(m_strokeMaxX, world.x());
        m_canvas->magnifierRelease(world, event->modifiers());
        update();
        if (onStrokeFinished)
            onStrokeFinished(m_strokeMaxX);
        event->accept();
    }

private:
    QPointer<CanvasWidget> m_canvas;
    bool m_dark = false;
    bool m_penActive = false;
    bool m_mouseActive = false;
    double m_strokeMaxX = 0.0;
};

EditorMagnifier::EditorMagnifier(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas) {
    setCornerRadius(20.0);

    m_view = new MagnifierWritingView(canvas, this);
    m_view->getWorldRect = [this] { return m_worldRect; };
    m_view->isAutoAdvance = [this] { return m_autoAdvance; };
    m_view->onStrokeStarted = [this] {
        m_advanceTimer.stop();
        if (m_slideAnim)
            m_slideAnim->stop();
    };
    m_view->onStrokeFinished = [this](double maxX) { onStrokeFinished(maxX); };

    const auto makeIcon = [this](const QString& icon, const QString& tip, auto fn) {
        auto* btn = new EditorIconButton(icon, QStringLiteral("ui"), this);
        btn->setFixedSize(32, 32);
        btn->setIconSizePx(17.0);
        btn->setRound(true);
        btn->setToolTip(tip);
        connect(btn, &EditorIconButton::clicked, this, fn);
        return btn;
    };

    m_prevBtn = makeIcon(QStringLiteral("chevL"), tr("Atrás"), [this] { advanceLeft(); });
    m_nextBtn = makeIcon(QStringLiteral("chevR"), tr("Adelante"), [this] { advanceRight(); });
    m_newlineBtn = makeIcon(QStringLiteral("chevD"), tr("Siguiente renglón"), [this] { nextLine(); });
    m_zoomOutBtn = makeIcon(QStringLiteral("minus"), tr("Menos zoom"), [this] { setZoom(m_zoom - kZoomStep); });
    m_zoomInBtn = makeIcon(QStringLiteral("plus"), tr("Más zoom"), [this] { setZoom(m_zoom + kZoomStep); });

    m_autoBtn = new EditorPillButton(tr("Auto"), true, this);
    m_autoBtn->setFixedHeight(30);
    connect(m_autoBtn, &EditorPillButton::clicked, this, [this] {
        m_autoAdvance = !m_autoAdvance;
        m_autoBtn->setActive(true);
        m_autoBtn->setText(m_autoAdvance ? tr("Auto") : tr("Manual"));
        layoutControls();
        if (m_autoBtn)
            m_autoBtn->setStyleSheet(QString());
        m_view->update();
    });
    m_closeBtn = makeIcon(QStringLiteral("x"), tr("Cerrar lupa"), [this] { closeMagnifier(); });

    m_advanceTimer.setSingleShot(true);
    m_advanceTimer.setInterval(520);
    connect(&m_advanceTimer, &QTimer::timeout, this, &EditorMagnifier::triggerAutoAdvance);

    m_slideAnim = new QVariantAnimation(this);
    m_slideAnim->setDuration(tokens::motion::Slide);
    m_slideAnim->setEasingCurve(tokens::motion::easeOut());
    connect(m_slideAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        const qreal t = v.toReal();
        const QPointF p = m_slideFrom + (m_slideTo - m_slideFrom) * t;
        m_worldRect.moveTopLeft(p);
        m_view->update();
        emit targetRectChanged();
    });

    hide();
}

void EditorMagnifier::openAtDefault() {
    if (!m_canvas)
        return;
    m_open = true;
    m_advanceTimer.stop();
    const QRectF sheet = m_canvas->currentSheetWorldRect();
    const Viewport vp = m_canvas->viewport();
    const auto toWorld = [&vp](const QPointF& s) {
        return QPointF((s.x() - vp.x) / std::max(0.05, vp.zoom), (s.y() - vp.y) / std::max(0.05, vp.zoom));
    };
    const QRectF vis(toWorld(QPointF(24.0, 76.0)),
                     toWorld(QPointF(std::max(100.0, m_canvas->width() - 24.0),
                                     std::max(140.0, m_canvas->height() - 140.0))));
    const QRectF area = sheet.intersects(vis) ? sheet.intersected(vis) : vis;
    updateWorldRectSize(false);
    const double startX = area.left() + 18.0;
    const double startY = area.top() + std::min(100.0, area.height() * 0.25);
    m_worldRect.moveTopLeft(QPointF(startX, startY));
    clampTargetToSheet(m_worldRect);
    m_lineStartX = m_worldRect.left();
    m_canvas->setMagnifierWatching(true);
    layoutControls();
    show();
    raise();
    m_view->update();
    emit targetRectChanged();
}

void EditorMagnifier::closeMagnifier() {
    if (!m_open && !isVisible())
        return;
    m_open = false;
    m_advanceTimer.stop();
    if (m_slideAnim)
        m_slideAnim->stop();
    if (m_canvas)
        m_canvas->setMagnifierWatching(false);
    hide();
    emit closed();
}

void EditorMagnifier::hideEvent(QHideEvent* event) {
    EditorGlassCard::hideEvent(event);
    m_advanceTimer.stop();
    if (m_canvas && !isVisible())
        m_canvas->setMagnifierWatching(false);
}

void EditorMagnifier::setTargetCenterWorld(const QPointF& center) {
    if (m_worldRect.isEmpty())
        updateWorldRectSize(false);
    m_advanceTimer.stop();
    if (m_slideAnim)
        m_slideAnim->stop();
    m_worldRect.moveCenter(center);
    clampTargetToSheet(m_worldRect);
    m_lineStartX = m_worldRect.left();
    m_view->update();
    emit targetRectChanged();
}

void EditorMagnifier::setZoom(double zoom) {
    const double next = std::clamp(zoom, kMinZoom, kMaxZoom);
    if (std::abs(next - m_zoom) < 1e-4)
        return;
    m_zoom = next;
    updateWorldRectSize(true);
    update();
    m_view->update();
    emit targetRectChanged();
}

void EditorMagnifier::updateWorldRectSize(bool keepCenter) {
    if (!m_canvas)
        return;
    const QPointF oldCenter = m_worldRect.center();
    const double viewW = std::max(160.0, double(m_view->width() > 0 ? m_view->width() : std::max(280, width() - 16)));
    const double viewH = std::max(120.0, double(m_view->height() > 0 ? m_view->height() : std::max(150, height() - kHeaderH - 10)));
    const double baseZoom = std::max(0.15, m_canvas->viewport().zoom);
    const double worldW = viewW / (baseZoom * m_zoom);
    const double worldH = viewH / (baseZoom * m_zoom);
    m_worldRect = QRectF(m_worldRect.topLeft(), QSizeF(worldW, worldH));
    if (keepCenter)
        m_worldRect.moveCenter(oldCenter);
    clampTargetToSheet(m_worldRect);
}

void EditorMagnifier::clampTargetToSheet(QRectF& rect) const {
    if (!m_canvas)
        return;
    const QRectF sheet = m_canvas->currentSheetWorldRect();
    if (sheet.isEmpty() || m_canvas->pageFormat() == PageFormat::Infinite)
        return;
    if (rect.width() < sheet.width())
        rect.moveLeft(std::clamp(rect.left(), sheet.left(), sheet.right() - rect.width()));
    else
        rect.moveLeft(sheet.center().x() - rect.width() * 0.5);
    if (rect.height() < sheet.height())
        rect.moveTop(std::clamp(rect.top(), sheet.top(), sheet.bottom() - rect.height()));
    else
        rect.moveTop(sheet.center().y() - rect.height() * 0.5);
}

void EditorMagnifier::animateTargetTo(const QPointF& targetTopLeft) {
    QRectF dst(targetTopLeft, m_worldRect.size());
    clampTargetToSheet(dst);
    if (!isVisible()) {
        m_worldRect = dst;
        emit targetRectChanged();
        return;
    }
    m_slideAnim->stop();
    m_slideFrom = m_worldRect.topLeft();
    m_slideTo = dst.topLeft();
    m_slideAnim->setStartValue(0.0);
    m_slideAnim->setEndValue(1.0);
    m_slideAnim->start();
}

void EditorMagnifier::advanceRight() {
    if (!m_canvas)
        return;
    const QRectF sheet = m_canvas->currentSheetWorldRect();
    const double step = m_worldRect.width() * kAdvanceStepFraction;
    if (m_canvas->pageFormat() != PageFormat::Infinite && !sheet.isEmpty()
        && m_worldRect.right() + step * 0.4 > sheet.right() - 16.0) {
        nextLine();
        return;
    }
    animateTargetTo(QPointF(m_worldRect.left() + step, m_worldRect.top()));
}

void EditorMagnifier::advanceLeft() {
    animateTargetTo(QPointF(m_worldRect.left() - m_worldRect.width() * kAdvanceStepFraction, m_worldRect.top()));
}

void EditorMagnifier::nextLine() {
    if (!m_canvas)
        return;
    const double stepY = std::max(m_canvas->currentPaperLineStepWorld(), m_worldRect.height() * 0.62);
    animateTargetTo(QPointF(m_lineStartX, m_worldRect.top() + stepY));
}

void EditorMagnifier::onStrokeFinished(double maxWorldX) {
    if (!m_autoAdvance || m_worldRect.isEmpty())
        return;
    if (maxWorldX >= m_worldRect.left() + m_worldRect.width() * kAutoMarginFraction)
        m_advanceTimer.start();
}

void EditorMagnifier::triggerAutoAdvance() {
    if (m_open && m_autoAdvance)
        advanceRight();
}

void EditorMagnifier::refresh() {
    if (isVisible())
        m_view->update();
}

void EditorMagnifier::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_view->applyTheme(dark);
    for (EditorIconButton* b : {m_prevBtn, m_nextBtn, m_newlineBtn, m_zoomOutBtn, m_zoomInBtn, m_closeBtn})
        b->applyEditorTheme(dark);
    m_autoBtn->applyEditorTheme(dark);
}

void EditorMagnifier::resizeEvent(QResizeEvent* event) {
    EditorGlassCard::resizeEvent(event);
    layoutControls();
    if (m_open) {
        updateWorldRectSize(true);
        emit targetRectChanged();
    }
}

void EditorMagnifier::layoutControls() {
    const int pad = 8;
    const int cy = (kHeaderH - 32) / 2;
    m_prevBtn->move(pad, cy);
    m_nextBtn->move(pad + 36, cy);
    m_newlineBtn->move(pad + 72, cy);

    const int cx = width() / 2;
    m_zoomOutBtn->move(cx - 60, cy);
    m_zoomInBtn->move(cx + 28, cy);

    m_closeBtn->move(width() - pad - 32, cy);
    const int autoW = std::max(64, m_autoBtn->sizeHint().width());
    m_autoBtn->setGeometry(width() - pad - 32 - 8 - autoW, (kHeaderH - 30) / 2, autoW, 30);

    m_view->setGeometry(pad, kHeaderH, std::max(100, width() - 2 * pad), std::max(80, height() - kHeaderH - pad));
}

void EditorMagnifier::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const int cx = width() / 2;
    const QRectF zBox(cx - 28.0, 6.0, 56.0, kHeaderH - 12.0);
    p.setFont(editorTabularFont(13.5, QFont::DemiBold));
    p.setPen(m_pal.text);
    p.drawText(zBox, Qt::AlignCenter, QStringLiteral("%1×").arg(m_zoom, 0, 'f', 1));
}

// ---------------- MagnifierTargetFrame ----------------

MagnifierTargetFrame::MagnifierTargetFrame(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    m_pal = editorPaletteFor(false);
    hide();
}

void MagnifierTargetFrame::applyEditorTheme(bool dark) {
    m_pal = editorPaletteFor(dark);
    update();
}

void MagnifierTargetFrame::syncFrom(EditorMagnifier* mag, CanvasWidget* canvas) {
    m_mag = mag;
    m_canvas = canvas;
    if (!mag || !canvas || !mag->isVisible()) {
        hide();
        return;
    }
    const QRectF wr = mag->targetWorldRect();
    if (wr.isEmpty()) {
        hide();
        return;
    }
    const QPoint topLeftInParent = parentWidget()->mapFromGlobal(canvas->mapToGlobal(canvas->worldToScreen(wr.topLeft()).toPoint()));
    const QPoint botRightInParent = parentWidget()->mapFromGlobal(canvas->mapToGlobal(canvas->worldToScreen(wr.bottomRight()).toPoint()));
    const QRect target(topLeftInParent, botRightInParent);
    if (target.width() < 8 || target.height() < 8) {
        hide();
        return;
    }
    const QRect geom = target.adjusted(-kFramePad, -(kHandleH + kFramePad), kFramePad, kFramePad);
    setGeometry(geom);
    m_frameRect = target.translated(-geom.topLeft());
    m_handleRect = QRect(m_frameRect.center().x() - kHandleW / 2,
                         m_frameRect.top() - kHandleH,
                         kHandleW, kHandleH);

    // Máscara hueca: solo el borde y el tirador superior capturan arrastres; el resto deja pasar eventos al lienzo.
    QRegion mask;
    const QRect outer = m_frameRect.adjusted(-4, -4, 4, 4);
    const QRect inner = m_frameRect.adjusted(4, 4, -4, -4);
    mask += QRegion(outer) - QRegion(inner);
    mask += m_handleRect.adjusted(-4, -2, 4, 4);
    setMask(mask);
    show();
    update();
}

void MagnifierTargetFrame::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(m_pal.selectionBlue, 2.2));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(m_frameRect), 6.0, 6.0);

    // Pastilla de agarre centrada en el borde superior.
    p.setPen(Qt::NoPen);
    p.setBrush(m_pal.selectionBlue);
    p.drawRoundedRect(QRectF(m_handleRect.adjusted(2, 2, -2, -2)), 7.0, 7.0);
    p.setPen(QPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap));
    const qreal cy = m_handleRect.center().y();
    p.drawLine(QPointF(m_handleRect.center().x() - 9.0, cy), QPointF(m_handleRect.center().x() + 9.0, cy));
}

void MagnifierTargetFrame::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !m_mag || !m_canvas)
        return;
    m_dragging = true;
    m_dragStartGlobal = event->globalPosition();
    m_dragStartCenterWorld = m_mag->targetWorldRect().center();
    setCursor(Qt::ClosedHandCursor);
    event->accept();
}

void MagnifierTargetFrame::mouseMoveEvent(QMouseEvent* event) {
    if (!m_dragging || !m_mag || !m_canvas)
        return;
    const QPointF deltaScreen = event->globalPosition() - m_dragStartGlobal;
    const double zoom = std::max(0.05, m_canvas->viewport().zoom);
    m_mag->setTargetCenterWorld(m_dragStartCenterWorld + deltaScreen / zoom);
    event->accept();
}

void MagnifierTargetFrame::mouseReleaseEvent(QMouseEvent* event) {
    if (m_dragging) {
        m_dragging = false;
        unsetCursor();
        event->accept();
    }
}

void MagnifierTargetFrame::tabletEvent(QTabletEvent* event) {
    event->ignore(); // Qt lo convierte en ratón para reutilizar el mismo arrastre
}

} // namespace finily
