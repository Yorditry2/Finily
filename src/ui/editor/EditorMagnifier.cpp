#include "ui/editor/EditorMagnifier.h"

#include "core/Utils.h"
#include "ui/CanvasWidget.h"
#include "ui/Motion.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorSheet.h"

#include <QElapsedTimer>
#include <QHideEvent>
#include <QLineF>
#include <QLinearGradient>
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
constexpr int kHeaderH = 46;
constexpr int kBottomGripH = 12;
constexpr int kDockSnapPx = 18;
constexpr double kAutoMarginFraction = 0.80;
constexpr double kAdvanceStepFraction = 0.62;
constexpr double kMinZoom = 1.5;
constexpr double kMaxZoom = 4.5;
constexpr double kZoomStep = 0.5;
constexpr int kFramePad = 6;
constexpr int kHandleH = 18;
constexpr int kHandleW = 48;

qint64 monoMs() {
    static const QElapsedTimer t = [] {
        QElapsedTimer timer;
        timer.start();
        return timer;
    }();
    return t.elapsed();
}

bool isInkToolForPalm(ToolType tool) {
    return tool == ToolType::Pen || tool == ToolType::Ballpoint
        || tool == ToolType::Highlighter || tool == ToolType::Eraser;
}

bool isPointerToolForHover(ToolType tool) {
    return tool == ToolType::Pen || tool == ToolType::Ballpoint || tool == ToolType::Highlighter;
}

// Botón vectorial nítido de retorno de renglón (↵) para la cápsula de navegación.
class ReturnLineButton final : public QWidget {
public:
    explicit ReturnLineButton(QWidget* parent) : QWidget(parent) {
        setFixedSize(34, 32);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QObject::tr("Siguiente renglón"));
        m_pal = editorPaletteFor(false);
    }

    std::function<void()> onClicked;

    void applyEditorTheme(bool dark) {
        m_pal = editorPaletteFor(dark);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        QRectF r(rect());
        if (m_pressed) {
            p.translate(r.center());
            p.scale(0.94, 0.94);
            p.translate(-r.center());
        }
        if (m_hovered || m_pressed) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(r.adjusted(2, 2, -2, -2), 9.0, 9.0);
        }
        const QPointF c = r.center();
        QPainterPath path;
        path.moveTo(c + QPointF(6.0, -5.0));
        path.lineTo(c + QPointF(6.0, 2.5));
        path.lineTo(c + QPointF(-6.0, 2.5));
        p.setPen(QPen(m_pal.icon, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
        p.drawLine(c + QPointF(-6.0, 2.5), c + QPointF(-2.5, -1.0));
        p.drawLine(c + QPointF(-6.0, 2.5), c + QPointF(-2.5, 6.0));
    }

    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; m_pressed = false; update(); }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) {
            m_pressed = true;
            update();
            e->accept();
        }
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        const bool hit = m_pressed && rect().contains(e->position().toPoint());
        m_pressed = false;
        update();
        if (hit && onClicked)
            onClicked();
        e->accept();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    EditorPalette m_pal;
    bool m_hovered = false;
    bool m_pressed = false;
};

// Botón circular ⇕: arrastrar cambia la altura de la regla sin tocar el borde inferior de Android;
// toque corto alterna entre alturas cómodas (210 / 270 / 340 px).
class HeightGripButton final : public QWidget {
public:
    explicit HeightGripButton(QWidget* parent) : QWidget(parent) {
        setFixedSize(32, 32);
        setCursor(Qt::SizeVerCursor);
        setToolTip(QObject::tr("Alto de la lupa (arrastra o toca)"));
        m_pal = editorPaletteFor(false);
    }

    std::function<void(qreal globalY)> onDragStart;
    std::function<void(qreal globalY)> onDragMove;
    std::function<void()> onDragEnd;
    std::function<void()> onTapped;

    void applyEditorTheme(bool dark) {
        m_pal = editorPaletteFor(dark);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        QRectF r(rect());
        if (m_pressed) {
            p.translate(r.center());
            p.scale(0.94, 0.94);
            p.translate(-r.center());
        }
        p.setPen(Qt::NoPen);
        p.setBrush((m_hovered || m_pressed) ? m_pal.fill2 : m_pal.fill1);
        p.drawEllipse(r);
        const QPointF c = r.center();
        p.setPen(QPen(m_dragging ? m_pal.selectionBlue : m_pal.icon, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(c + QPointF(0.0, -6.5), c + QPointF(0.0, 6.5));
        p.drawLine(c + QPointF(-3.4, -3.3), c + QPointF(0.0, -6.7));
        p.drawLine(c + QPointF(3.4, -3.3), c + QPointF(0.0, -6.7));
        p.drawLine(c + QPointF(-3.4, 3.3), c + QPointF(0.0, 6.7));
        p.drawLine(c + QPointF(3.4, 3.3), c + QPointF(0.0, 6.7));
    }

    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; if (!m_pressed) update(); }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton)
            return;
        m_pressed = true;
        m_dragging = false;
        m_startGlobalY = e->globalPosition().y();
        update();
        e->accept();
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (!m_pressed)
            return;
        const qreal gy = e->globalPosition().y();
        if (!m_dragging && std::abs(gy - m_startGlobalY) >= 5.0) {
            m_dragging = true;
            if (onDragStart)
                onDragStart(m_startGlobalY);
            update();
        }
        if (m_dragging && onDragMove)
            onDragMove(gy);
        e->accept();
    }
    void mouseReleaseEvent(QMouseEvent*) override {
        const bool wasDrag = m_dragging;
        const bool wasPress = m_pressed;
        m_pressed = false;
        m_dragging = false;
        update();
        if (wasDrag) {
            if (onDragEnd)
                onDragEnd();
        } else if (wasPress && onTapped) {
            onTapped();
        }
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    EditorPalette m_pal;
    bool m_hovered = false;
    bool m_pressed = false;
    bool m_dragging = false;
    qreal m_startGlobalY = 0.0;
};

// Pastilla Apple para Auto / Manual con puntito indicador de estado.
class AutoPillButton final : public QWidget {
public:
    explicit AutoPillButton(bool autoOn, QWidget* parent)
        : QWidget(parent), m_auto(autoOn) {
        setCursor(Qt::PointingHandCursor);
        m_pal = editorPaletteFor(false);
        setFixedSize(sizeHint());
    }

    std::function<void()> onClicked;

    void setAuto(bool on) {
        if (m_auto == on)
            return;
        m_auto = on;
        setFixedSize(sizeHint());
        update();
    }

    void applyEditorTheme(bool dark) {
        m_dark = dark;
        m_pal = editorPaletteFor(dark);
        update();
    }

    QSize sizeHint() const override {
        const QString txt = m_auto ? QObject::tr("Auto") : QObject::tr("Manual");
        const int w = int(std::ceil(QFontMetricsF(editorFont(13.0, QFont::DemiBold)).horizontalAdvance(txt))) + 34;
        return {std::max(68, w), 32};
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        QRectF r(rect());
        if (m_pressed) {
            p.translate(r.center());
            p.scale(0.96, 0.96);
            p.translate(-r.center());
        }
        if (m_auto) {
            const QColor bg = m_dark ? QColor(10, 132, 255, 58) : QColor(10, 132, 255, 36);
            const QColor border = QColor(10, 132, 255, m_hovered ? 140 : 106);
            p.setBrush(bg);
            p.setPen(QPen(border, 1.0));
        } else {
            p.setBrush(m_hovered ? m_pal.fill2 : m_pal.fill1);
            p.setPen(Qt::NoPen);
        }
        p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), r.height() * 0.5, r.height() * 0.5);

        const QColor fg = m_auto ? m_pal.selectionBlue : m_pal.text2;
        p.setPen(Qt::NoPen);
        p.setBrush(fg);
        p.drawEllipse(QPointF(14.0, r.center().y()), 3.0, 3.0);

        p.setPen(fg);
        p.setFont(editorFont(13.0, QFont::DemiBold));
        const QString txt = m_auto ? QObject::tr("Auto") : QObject::tr("Manual");
        p.drawText(r.adjusted(22.0, 0.0, -10.0, 0.0), Qt::AlignCenter, txt);
    }

    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; m_pressed = false; update(); }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) {
            m_pressed = true;
            update();
            e->accept();
        }
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        const bool hit = m_pressed && rect().contains(e->position().toPoint());
        m_pressed = false;
        update();
        if (hit && onClicked)
            onClicked();
        e->accept();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    EditorPalette m_pal;
    bool m_dark = false;
    bool m_auto = true;
    bool m_hovered = false;
    bool m_pressed = false;
};
} // namespace

// Zona de escritura ampliada: mapea eventos de S Pen y ratón directamente al mundo de la hoja.
class MagnifierWritingView : public QWidget {
public:
    explicit MagnifierWritingView(CanvasWidget* canvas, QWidget* parent)
        : QWidget(parent), m_canvas(canvas) {
        setAttribute(Qt::WA_OpaquePaintEvent, false);
        setAttribute(Qt::WA_TabletTracking, true);
        setMouseTracking(true);
        setProperty("magnifierWritingView", true);
    }

    std::function<QRectF()> getWorldRect;
    std::function<bool()> isAutoAdvance;
    std::function<void()> onStrokeStarted;
    std::function<void(double worldX)> onStrokeMoved;
    std::function<void(double maxWorldX, bool wasEraser)> onStrokeFinished;
    std::function<void(const QPointF& deltaWorld)> onPanWorldDelta;

    bool isInteracting() const { return m_penActive || m_mouseActive || m_fingerPanning; }

    void setPenInBlueZone(bool inside) {
        if (m_penInBlueZone != inside) {
            m_penInBlueZone = inside;
            update();
        }
    }

    void invalidateBackdrop() {
        m_backdropDirty = true;
        update();
    }

    void applyTheme(bool dark) {
        if (m_dark != dark) {
            m_dark = dark;
            m_backdropDirty = true;
        }
        update();
    }

protected:
    struct BackdropKey {
        uint64_t revision = 0;
        int pageIndex = -1;
        QRectF worldRect;
        QSize size;
        double dpr = 1.0;
        bool darkUi = false;
        bool sheetDark = false;
        int tpl = 0;
        double tplScale = 1.0;
        QRgb paperRgba = 0;

        bool operator==(const BackdropKey& o) const {
            return revision == o.revision && pageIndex == o.pageIndex
                && worldRect == o.worldRect && size == o.size
                && std::abs(dpr - o.dpr) < 1e-4 && darkUi == o.darkUi
                && sheetDark == o.sheetDark && tpl == o.tpl
                && std::abs(tplScale - o.tplScale) < 1e-6 && paperRgba == o.paperRgba;
        }
    };

    QPointF localToWorld(const QPointF& local) const {
        const QRectF wr = getWorldRect ? getWorldRect() : QRectF();
        if (wr.isEmpty() || width() <= 0 || height() <= 0)
            return wr.topLeft();
        const double sx = wr.width() / double(width());
        const double sy = wr.height() / double(height());
        return {wr.left() + local.x() * sx, wr.top() + local.y() * sy};
    }

    void ensureBackdropCache(const QRectF& wr) {
        if (!m_canvas || wr.isEmpty() || width() <= 0 || height() <= 0)
            return;
        const double dpr = std::max(1.0, devicePixelRatioF());
        const BackdropKey key{
            m_canvas->contentRevision(),
            m_canvas->currentPageIndex(),
            wr,
            size(),
            dpr,
            m_dark,
            m_canvas->isCurrentSheetDark(),
            int(m_canvas->backgroundTemplate()),
            m_canvas->templateScale(),
            m_canvas->paperColor().rgba(),
        };
        if (!m_backdropDirty && !m_backdropCache.isNull() && m_backdropKey == key)
            return;
        const QSize px(std::max(1, int(std::ceil(width() * dpr))),
                       std::max(1, int(std::ceil(height() * dpr))));
        if (m_backdropCache.size() != px || std::abs(m_backdropCache.devicePixelRatio() - dpr) > 1e-4)
            m_backdropCache = QPixmap(px);
        m_backdropCache.setDevicePixelRatio(dpr);
        m_backdropCache.fill(Qt::transparent);
        QPainter cp(&m_backdropCache);
        cp.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        m_canvas->renderWorldRegion(cp, wr, QRectF(0.0, 0.0, double(width()), double(height())), false);
        m_backdropKey = key;
        m_backdropDirty = false;
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const QRectF area(rect());
        QPainterPath clip;
        clip.addRoundedRect(area, 14.0, 14.0);
        p.setClipPath(clip);

        const QRectF wr = getWorldRect ? getWorldRect() : QRectF();
        if (m_canvas && !wr.isEmpty()) {
            ensureBackdropCache(wr);
            if (!m_backdropCache.isNull())
                p.drawPixmap(QPointF(0.0, 0.0), m_backdropCache);
            m_canvas->renderWorldActiveOverlay(p, wr, area);
        }

        // Sombra interior superior muy sutil para sensación de lente empotrada.
        QLinearGradient innerTop(0.0, area.top(), 0.0, area.top() + 8.0);
        innerTop.setColorAt(0.0, QColor(0, 0, 0, m_dark ? 42 : 16));
        innerTop.setColorAt(1.0, Qt::transparent);
        p.fillRect(QRectF(area.left(), area.top(), area.width(), 8.0), innerTop);

        if (isAutoAdvance && isAutoAdvance()) {
            // Zona azul derecha (último 20%) con degradado suave y brillo sutil al escribir encima.
            const qreal lineX = area.left() + area.width() * kAutoMarginFraction;
            QLinearGradient blueGrad(lineX, 0.0, area.right(), 0.0);
            const int peakAlpha = m_penInBlueZone ? (m_dark ? 68 : 46) : (m_dark ? 36 : 24);
            blueGrad.setColorAt(0.0, QColor(10, 132, 255, m_penInBlueZone ? 20 : 8));
            blueGrad.setColorAt(1.0, QColor(10, 132, 255, peakAlpha));
            p.fillRect(QRectF(lineX, area.top(), area.right() - lineX, area.height()), blueGrad);

            QPen dash(QColor(10, 132, 255, m_penInBlueZone ? 190 : (m_dark ? 130 : 102)), 1.25, Qt::DashLine);
            p.setPen(dash);
            p.drawLine(QPointF(lineX, area.top() + 8.0), QPointF(lineX, area.bottom() - 8.0));

            // Chevrón discreto indicando avance automático hacia la derecha.
            const QPointF cc(lineX + (area.right() - lineX) * 0.5, area.center().y());
            p.setPen(QPen(QColor(10, 132, 255, m_penInBlueZone ? 190 : 96), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawLine(cc + QPointF(-4.0, -7.0), cc + QPointF(3.0, 0.0));
            p.drawLine(cc + QPointF(3.0, 0.0), cc + QPointF(-4.0, 7.0));
        }

        if (m_eraserRingVisible && m_canvas && !wr.isEmpty()) {
            const qreal r = std::max<qreal>(4.0, (m_canvas->eraserSize() * 0.5) * (double(width()) / wr.width()));
            p.setBrush(QColor(239, 68, 68, 28));
            p.setPen(QPen(QColor(239, 68, 68, 185), 1.5));
            p.drawEllipse(m_eraserRingLocal, r, r);
        } else if (m_penHoverVisible && m_canvas && !wr.isEmpty()) {
            const qreal r = std::clamp<qreal>((m_canvas->strokeSize() * 0.5) * (double(width()) / wr.width()),
                                              2.5, 18.0);
            QColor fill = m_canvas->inkColor();
            fill.setAlpha(155);
            const QColor halo = m_dark ? QColor(255, 255, 255, 165) : QColor(15, 23, 42, 110);
            p.setBrush(fill);
            p.setPen(QPen(halo, 1.0));
            p.drawEllipse(m_penHoverLocal, r, r);
        }

        p.setPen(QPen(m_dark ? QColor(255, 255, 255, 36) : QColor(0, 0, 0, 26), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(clip);
    }

    void tabletEvent(QTabletEvent* event) override {
        if (!m_canvas) {
            event->accept();
            return;
        }
        const QEvent::Type type = event->type();
        if (type == QEvent::TabletEnterProximity) {
            event->accept();
            return;
        }
        if (type == QEvent::TabletLeaveProximity) {
            const bool needUpdate = m_eraserRingVisible || m_penHoverVisible || m_penInBlueZone;
            m_eraserRingVisible = false;
            m_penHoverVisible = false;
            m_penInBlueZone = false;
            m_lastTabletButtons = Qt::NoButton;
            if (m_penActive) {
                const bool wasEraser = m_activeEraser;
                m_penActive = false;
                m_activeEraser = false;
                m_backdropDirty = true;
                m_canvas->magnifierRelease(localToWorld(event->position()), event->modifiers());
                if (onStrokeFinished)
                    onStrokeFinished(m_strokeMaxX, wasEraser);
            }
            if (needUpdate)
                update();
            event->accept();
            return;
        }
        if (type != QEvent::TabletPress && type != QEvent::TabletMove && type != QEvent::TabletRelease) {
            event->accept();
            return;
        }

        const QPointF world = localToWorld(event->position());
        const quint64 ts = quint64(event->timestamp());
        const bool eraserTip = m_canvas->stylusEraserTipEnabled()
            && event->pointerType() == QPointingDevice::PointerType::Eraser;
        const Qt::MouseButton lowerBtn = m_canvas->swapPenButtons() ? Qt::RightButton : Qt::MiddleButton;
        const Qt::MouseButton upperBtn = m_canvas->swapPenButtons() ? Qt::MiddleButton : Qt::RightButton;
        Qt::MouseButtons effectiveBtns = event->buttons();
        const Qt::MouseButton btn = event->button();
        if (type == QEvent::TabletPress && btn != Qt::NoButton)
            effectiveBtns |= btn;
        else if (type == QEvent::TabletRelease && btn != Qt::NoButton)
            effectiveBtns &= ~btn;
        m_lastTabletButtons = effectiveBtns;

        const bool isLowerDown = effectiveBtns.testFlag(lowerBtn);
        const bool isUpperDown = effectiveBtns.testFlag(upperBtn);
        const bool holdErase = (m_canvas->stylusLowerAction() == TabletAction::HoldEraser && isLowerDown)
            || (m_canvas->stylusUpperAction() == TabletAction::HoldEraser && isUpperDown);
        const bool useEraser = eraserTip || holdErase;
        const bool isPressEvt = (type == QEvent::TabletPress);
        const bool isReleaseEvt = (type == QEvent::TabletRelease);
        // Pulsar solo el botón lateral del S Pen en hover (sin LeftButton) nunca debe iniciar trazo ni desplazar la hoja.
        const bool curTip = !isReleaseEvt
            && (m_penActive
                    ? (effectiveBtns.testFlag(Qt::LeftButton) || event->pressure() > 0.01)
                    : ((isPressEvt && (btn == Qt::LeftButton || btn == Qt::NoButton))
                       || effectiveBtns.testFlag(Qt::LeftButton)));

        const bool showEraserRing = useEraser || m_canvas->tool() == ToolType::Eraser;
        const bool ringChanged = (showEraserRing != m_eraserRingVisible)
            || (showEraserRing && QLineF(m_eraserRingLocal, event->position()).length() >= 0.5);
        m_eraserRingVisible = showEraserRing;
        m_eraserRingLocal = event->position();

        const bool showPenHover = !showEraserRing && !curTip
            && (m_canvas->tabletPointerVisible() || m_canvas->presentationMode())
            && isPointerToolForHover(m_canvas->tool());
        const bool hoverChanged = (showPenHover != m_penHoverVisible)
            || (showPenHover && QLineF(m_penHoverLocal, event->position()).length() >= 0.5);
        m_penHoverVisible = showPenHover;
        m_penHoverLocal = event->position();

        if (!m_penActive && curTip) {
            m_penActive = true;
            m_activeEraser = useEraser;
            m_strokeMaxX = world.x();
            if (onStrokeStarted)
                onStrokeStarted();
            const QPointF mappedWorld = localToWorld(event->position());
            m_strokeMaxX = mappedWorld.x();
            m_canvas->magnifierPress(mappedWorld, event->pressure(), event->xTilt(), event->yTilt(), ts,
                                     true, useEraser, Qt::LeftButton, event->modifiers());
            if (!useEraser && onStrokeMoved)
                onStrokeMoved(mappedWorld.x());
            if (useEraser || m_canvas->tool() == ToolType::Eraser)
                m_backdropDirty = true;
            update();
        } else if (m_penActive && curTip) {
            if (useEraser != m_activeEraser) {
                m_canvas->magnifierRelease(world, event->modifiers());
                m_activeEraser = useEraser;
                m_strokeMaxX = world.x();
                m_canvas->magnifierPress(world, event->pressure(), event->xTilt(), event->yTilt(), ts,
                                         true, useEraser, Qt::LeftButton, event->modifiers());
                m_backdropDirty = true;
                update();
            } else {
                m_strokeMaxX = std::max(m_strokeMaxX, world.x());
                m_canvas->magnifierMove(world, event->pressure(), event->xTilt(), event->yTilt(), ts,
                                        true, useEraser, event->modifiers());
                if (!useEraser && onStrokeMoved)
                    onStrokeMoved(world.x());
                if (useEraser || m_canvas->tool() == ToolType::Eraser)
                    m_backdropDirty = true;
                update();
            }
        } else if (m_penActive && !curTip) {
            const bool wasEraser = m_activeEraser;
            m_penActive = false;
            m_activeEraser = false;
            m_penInBlueZone = false;
            m_strokeMaxX = std::max(m_strokeMaxX, world.x());
            m_canvas->magnifierRelease(world, event->modifiers());
            m_backdropDirty = true;
            update();
            if (onStrokeFinished)
                onStrokeFinished(m_strokeMaxX, wasEraser);
        } else if (ringChanged || hoverChanged) {
            update();
        }
        event->accept();
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (!m_canvas || m_penActive) {
            event->accept();
            return;
        }
        if (event->button() != Qt::LeftButton) {
            event->accept();
            return;
        }
        if (tabletUi() && m_canvas->palmRejectionEnabled() && isInkToolForPalm(m_canvas->tool())) {
            m_fingerPanPending = true;
            m_fingerPanning = false;
            m_fingerPanStartLocal = event->position();
            m_fingerPanLastLocal = event->position();
            event->accept();
            return;
        }
        m_mouseActive = true;
        if (onStrokeStarted)
            onStrokeStarted();
        const QPointF world = localToWorld(event->position());
        m_strokeMaxX = world.x();
        m_canvas->magnifierPress(world, 0.5, 0.0, 0.0, quint64(event->timestamp()),
                                 false, false, Qt::LeftButton, event->modifiers());
        if (onStrokeMoved)
            onStrokeMoved(world.x());
        if (m_canvas->tool() == ToolType::Eraser)
            m_backdropDirty = true;
        update();
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (!m_canvas || m_penActive) {
            event->accept();
            return;
        }
        if (m_fingerPanPending || m_fingerPanning) {
            if (!m_fingerPanning) {
                if (QLineF(m_fingerPanStartLocal, event->position()).length() < 6.0) {
                    event->accept();
                    return;
                }
                m_fingerPanning = true;
                m_fingerPanLastLocal = event->position();
                if (onStrokeStarted)
                    onStrokeStarted();
            }
            const QRectF wr = getWorldRect ? getWorldRect() : QRectF();
            if (!wr.isEmpty() && width() > 0 && height() > 0) {
                const QPointF deltaLocal = event->position() - m_fingerPanLastLocal;
                m_fingerPanLastLocal = event->position();
                const QPointF deltaWorld(-deltaLocal.x() * wr.width() / double(width()),
                                         -deltaLocal.y() * wr.height() / double(height()));
                if (onPanWorldDelta)
                    onPanWorldDelta(deltaWorld);
            }
            event->accept();
            return;
        }
        if (!m_mouseActive) {
            event->accept();
            return;
        }
        const QPointF world = localToWorld(event->position());
        m_strokeMaxX = std::max(m_strokeMaxX, world.x());
        m_canvas->magnifierMove(world, 0.5, 0.0, 0.0, quint64(event->timestamp()),
                                false, false, event->modifiers());
        if (onStrokeMoved)
            onStrokeMoved(world.x());
        if (m_canvas->tool() == ToolType::Eraser)
            m_backdropDirty = true;
        update();
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (m_fingerPanPending || m_fingerPanning) {
            m_fingerPanPending = false;
            m_fingerPanning = false;
            event->accept();
            return;
        }
        if (!m_canvas || !m_mouseActive) {
            event->accept();
            return;
        }
        m_mouseActive = false;
        m_penInBlueZone = false;
        const QPointF world = localToWorld(event->position());
        m_strokeMaxX = std::max(m_strokeMaxX, world.x());
        const bool wasEraser = (m_canvas->tool() == ToolType::Eraser);
        m_canvas->magnifierRelease(world, event->modifiers());
        m_backdropDirty = true;
        update();
        if (onStrokeFinished)
            onStrokeFinished(m_strokeMaxX, wasEraser);
        event->accept();
    }

    void leaveEvent(QEvent* event) override {
        if (m_eraserRingVisible || m_penHoverVisible) {
            m_eraserRingVisible = false;
            m_penHoverVisible = false;
            update();
        }
        QWidget::leaveEvent(event);
    }

    void hideEvent(QHideEvent* event) override {
        m_eraserRingVisible = false;
        m_penHoverVisible = false;
        m_penInBlueZone = false;
        m_fingerPanPending = false;
        m_fingerPanning = false;
        m_lastTabletButtons = Qt::NoButton;
        m_backdropCache = {};
        m_backdropDirty = true;
        if (m_canvas && (m_penActive || m_mouseActive)) {
            m_penActive = false;
            m_activeEraser = false;
            m_mouseActive = false;
            m_backdropDirty = true;
            m_canvas->magnifierRelease(localToWorld(m_eraserRingLocal), Qt::NoModifier);
        }
        QWidget::hideEvent(event);
    }

private:
    QPointer<CanvasWidget> m_canvas;
    bool m_dark = false;
    bool m_penActive = false;
    bool m_activeEraser = false;
    bool m_mouseActive = false;
    bool m_fingerPanPending = false;
    bool m_fingerPanning = false;
    QPointF m_fingerPanStartLocal;
    QPointF m_fingerPanLastLocal;
    bool m_eraserRingVisible = false;
    QPointF m_eraserRingLocal;
    bool m_penHoverVisible = false;
    QPointF m_penHoverLocal;
    bool m_penInBlueZone = false;
    Qt::MouseButtons m_lastTabletButtons = Qt::NoButton;
    double m_strokeMaxX = 0.0;
    QPixmap m_backdropCache;
    BackdropKey m_backdropKey;
    bool m_backdropDirty = true;
};

EditorMagnifier::EditorMagnifier(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas) {
    setCornerRadius(0.0);

    m_zoom = std::clamp(readAppSetting(QStringLiteral("magnifier/zoom"), 2.5).toDouble(), kMinZoom, kMaxZoom);
    const int savedHeight = readAppSetting(QStringLiteral("magnifier/height"), 0).toInt();
    if (savedHeight > 0)
        m_customHeight = std::clamp(savedHeight, 180, 520);
    m_autoAdvance = readAppSetting(QStringLiteral("magnifier/autoAdvance"), true).toBool();
    m_dockedBottom = readAppSetting(QStringLiteral("magnifier/dockedBottom"), true).toBool();
    m_yFraction = std::clamp(readAppSetting(QStringLiteral("magnifier/yFraction"), 1.0).toDouble(), 0.0, 1.0);

    m_view = new MagnifierWritingView(canvas, this);
    m_view->getWorldRect = [this] { return m_worldRect; };
    m_view->isAutoAdvance = [this] { return m_autoAdvance; };
    m_view->onStrokeStarted = [this] { onStrokeStarted(); };
    m_view->onStrokeMoved = [this](double worldX) { onStrokeMoved(worldX); };
    m_view->onStrokeFinished = [this](double maxX, bool wasEraser) { onStrokeFinished(maxX, wasEraser); };
    m_view->onPanWorldDelta = [this](const QPointF& deltaWorld) {
        if (m_worldRect.isEmpty())
            return;
        m_advanceTimer.stop();
        if (m_slideAnim)
            m_slideAnim->stop();
        m_worldRect.translate(deltaWorld);
        clampTargetToSheet(m_worldRect);
        ensureTargetVisibleOnCanvas();
        m_view->update();
        emit targetRectChanged();
    };

    const auto makeSegIcon = [this](const QString& icon, const QString& tip, auto fn) {
        auto* btn = new EditorIconButton(icon, QStringLiteral("ui"), this);
        btn->setFixedSize(34, 32);
        btn->setIconSizePx(16.0);
        btn->setRound(false);
        btn->setToolTip(tip);
        connect(btn, &EditorIconButton::clicked, this, fn);
        return btn;
    };

    m_prevBtn = makeSegIcon(QStringLiteral("chevL"), tr("Atrás"), [this] { advanceLeft(); });
    m_nextBtn = makeSegIcon(QStringLiteral("chevR"), tr("Adelante"), [this] { advanceRight(); });
    auto* newlineBtn = new ReturnLineButton(this);
    newlineBtn->onClicked = [this] { nextLine(); };
    m_newlineBtn = newlineBtn;

    m_zoomOutBtn = makeSegIcon(QStringLiteral("minus"), tr("Menos zoom"), [this] { setZoom(m_zoom - kZoomStep); });
    m_zoomInBtn = makeSegIcon(QStringLiteral("plus"), tr("Más zoom"), [this] { setZoom(m_zoom + kZoomStep); });

    auto* autoBtn = new AutoPillButton(m_autoAdvance, this);
    autoBtn->onClicked = [this, autoBtn] {
        m_autoAdvance = !m_autoAdvance;
        m_advanceTimer.stop();
        m_view->setPenInBlueZone(false);
        writeAppSetting(QStringLiteral("magnifier/autoAdvance"), m_autoAdvance);
        autoBtn->setAuto(m_autoAdvance);
        layoutControls();
        m_view->update();
    };
    m_autoBtn = autoBtn;

    auto* heightBtn = new HeightGripButton(this);
    heightBtn->onDragStart = [this](qreal gy) {
        m_resizingHeight = true;
        m_dragStartGlobalY = gy;
        m_resizeStartHeight = height();
    };
    heightBtn->onDragMove = [this](qreal gy) {
        const int dy = int(std::lround(m_dragStartGlobalY - gy));
        emit heightDragRequested(m_resizeStartHeight + dy);
    };
    heightBtn->onDragEnd = [this] {
        m_resizingHeight = false;
        writeAppSetting(QStringLiteral("magnifier/height"), m_customHeight > 0 ? m_customHeight : height());
    };
    heightBtn->onTapped = [this] { cyclePresetHeight(); };
    m_heightBtn = heightBtn;

    m_closeBtn = new EditorIconButton(QStringLiteral("x"), QStringLiteral("ui"), this);
    m_closeBtn->setFixedSize(32, 32);
    m_closeBtn->setIconSizePx(16.0);
    m_closeBtn->setRound(true);
    m_closeBtn->setToolTip(tr("Cerrar lupa"));
    connect(m_closeBtn, &EditorIconButton::clicked, this, [this] { closeMagnifier(); });

    m_advanceTimer.setSingleShot(true);
    m_advanceTimer.setInterval(520);
    connect(&m_advanceTimer, &QTimer::timeout, this, &EditorMagnifier::triggerAutoAdvance);

    m_slideAnim = new QVariantAnimation(this);
    m_slideAnim->setDuration(200);
    m_slideAnim->setEasingCurve(tokens::motion::easeOut());
    connect(m_slideAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        const qreal t = v.toReal();
        const QPointF p = m_slideFrom + (m_slideTo - m_slideFrom) * t;
        m_worldRect.moveTopLeft(p);
        m_view->update();
        emit targetRectChanged();
    });
    connect(m_slideAnim, &QVariantAnimation::finished, this, [this] {
        ensureTargetVisibleOnCanvas();
        emit targetRectChanged();
    });

    hide();
}

int EditorMagnifier::preferredHeight(int hostHeight) const {
    if (m_customHeight > 0)
        return std::clamp(m_customHeight, 180, std::max(220, int(hostHeight * 0.45)));
    return tabletUi() ? std::clamp(int(hostHeight * 0.31), 220, 310) : 230;
}

void EditorMagnifier::setPreferredHeight(int height) {
    m_customHeight = std::clamp(height, 180, 520);
    if (!m_resizingHeight && !m_resizingBottom)
        writeAppSetting(QStringLiteral("magnifier/height"), m_customHeight);
}

int EditorMagnifier::preferredY(int hostHeight, int minY, int magHeight) const {
    const int maxY = std::max(minY, hostHeight - magHeight);
    if (m_dockedBottom)
        return maxY;
    return std::clamp(minY + int(std::lround(m_yFraction * double(maxY - minY))), minY, maxY);
}

void EditorMagnifier::setPreferredY(int y, int hostHeight, int minY) {
    const int maxY = std::max(minY, hostHeight - height());
    const int clamped = std::clamp(y, minY, maxY);
    const bool docked = (maxY - clamped) <= kDockSnapPx;
    const bool dockChanged = (m_dockedBottom != docked);
    m_dockedBottom = docked;
    m_yFraction = docked ? 1.0 : (maxY > minY ? double(clamped - minY) / double(maxY - minY) : 0.0);
    if (dockChanged)
        layoutControls();
    if (!m_draggingPos)
        persistPosition();
    update();
}

void EditorMagnifier::persistPosition() const {
    writeAppSetting(QStringLiteral("magnifier/dockedBottom"), m_dockedBottom);
    writeAppSetting(QStringLiteral("magnifier/yFraction"), m_yFraction);
}

void EditorMagnifier::cyclePresetHeight() {
    const int cur = height();
    const int next = (cur < 240) ? 270 : (cur < 310) ? 340 : 210;
    m_customHeight = next;
    writeAppSetting(QStringLiteral("magnifier/height"), m_customHeight);
    emit heightDragRequested(next);
}

void EditorMagnifier::toggleMidScreenDock() {
    const int hostH = parentWidget() ? parentWidget()->height() : (m_canvas ? m_canvas->height() : 800);
    const int minY = 64;
    const int maxY = std::max(minY, hostH - height());
    if (m_dockedBottom) {
        m_dockedBottom = false;
        m_yFraction = 0.48;
    } else {
        m_dockedBottom = true;
        m_yFraction = 1.0;
    }
    persistPosition();
    const int targetY = m_dockedBottom ? maxY : minY + int(std::lround(m_yFraction * double(maxY - minY)));
    emit positionDragRequested(targetY);
    ensureTargetVisibleOnCanvas();
    update();
}

void EditorMagnifier::openAtDefault() {
    if (!m_canvas)
        return;
    m_open = true;
    m_advanceTimer.stop();
    layoutControls();
    const QRectF sheet = m_canvas->currentSheetWorldRect();
    const Viewport vp = m_canvas->viewport();
    const auto toWorld = [&vp](const QPointF& s) {
        return QPointF((s.x() - vp.x) / std::max(0.05, vp.zoom), (s.y() - vp.y) / std::max(0.05, vp.zoom));
    };
    const double bottomVis = std::max(140.0, double(m_canvas->height() - height() - 20));
    const QRectF vis(toWorld(QPointF(24.0, 76.0)),
                     toWorld(QPointF(std::max(100.0, m_canvas->width() - 24.0), bottomVis)));
    const QRectF area = sheet.intersects(vis) ? sheet.intersected(vis) : vis;
    updateWorldRectSize(false);
    const double startX = area.left() + 18.0;
    const double startY = area.top() + std::min(80.0, area.height() * 0.20);
    m_worldRect.moveTopLeft(QPointF(startX, startY));
    clampTargetToSheet(m_worldRect);
    m_lineStartX = m_worldRect.left();
    m_canvas->setMagnifierWatching(true);
    ensureTargetVisibleOnCanvas();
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
    m_view->setPenInBlueZone(false);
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
    m_view->setPenInBlueZone(false);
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
    writeAppSetting(QStringLiteral("magnifier/zoom"), m_zoom);
    updateWorldRectSize(true);
    update();
    m_view->invalidateBackdrop();
    emit targetRectChanged();
}

void EditorMagnifier::updateWorldRectSize(bool keepCenter) {
    if (!m_canvas)
        return;
    const QPointF oldCenter = m_worldRect.center();
    const double viewW = std::max(160.0, double(m_view->width() > 0 ? m_view->width() : std::max(280, width() - 20)));
    const double viewH = std::max(120.0, double(m_view->height() > 0 ? m_view->height() : std::max(150, height() - kHeaderH - 12)));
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

void EditorMagnifier::ensureTargetVisibleOnCanvas() {
    if (!m_canvas || m_worldRect.isEmpty())
        return;
    const QPointF tl = m_canvas->worldToScreen(m_worldRect.topLeft());
    const QPointF br = m_canvas->worldToScreen(m_worldRect.bottomRight());
    const double canvasH = double(m_canvas->height());
    const double canvasW = double(m_canvas->width());
    const double topLimit = 72.0;
    const double bottomScreen = std::max(topLimit + 40.0, canvasH - 16.0);
    const double leftLimit = 20.0;
    const double rightLimit = std::max(120.0, canvasW - 20.0);

    const bool hasParent = parentWidget() != nullptr;
    const double rulerTop = hasParent ? double(y()) : (canvasH - double(height()));
    const double rulerBottom = hasParent ? double(y() + height()) : canvasH;

    const double upperBottom = std::min(bottomScreen, rulerTop - 16.0);
    const double lowerTop = std::max(topLimit, rulerBottom + 16.0);
    const double targetH = br.y() - tl.y();
    const bool fitsUpperNow = (tl.y() >= topLimit && br.y() <= upperBottom);
    const bool fitsLowerNow = (tl.y() >= lowerTop && br.y() <= bottomScreen);

    double dy = 0.0;
    if (!fitsUpperNow && !fitsLowerNow) {
        const double upperAvail = upperBottom - topLimit;
        const double lowerAvail = bottomScreen - lowerTop;
        const bool useUpper = (upperAvail >= targetH + 24.0) || (upperAvail >= lowerAvail);
        if (useUpper) {
            if (br.y() > upperBottom)
                dy = upperBottom - br.y();
            if (tl.y() + dy < topLimit)
                dy = topLimit - tl.y();
        } else {
            if (br.y() > bottomScreen)
                dy = bottomScreen - br.y();
            if (tl.y() + dy < lowerTop)
                dy = lowerTop - tl.y();
        }
    }

    double dx = 0.0;
    if (br.x() > rightLimit)
        dx = rightLimit - br.x();
    if (tl.x() + dx < leftLimit)
        dx = leftLimit - tl.x();
    if (std::abs(dx) > 0.5 || std::abs(dy) > 0.5)
        m_canvas->panByScreenDelta(QPointF(dx, dy));
}

void EditorMagnifier::animateTargetTo(const QPointF& targetTopLeft) {
    QRectF dst(targetTopLeft, m_worldRect.size());
    clampTargetToSheet(dst);
    if (!isVisible()) {
        m_worldRect = dst;
        ensureTargetVisibleOnCanvas();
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
    m_advanceTimer.stop();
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
    m_advanceTimer.stop();
    animateTargetTo(QPointF(m_worldRect.left() - m_worldRect.width() * kAdvanceStepFraction, m_worldRect.top()));
}

void EditorMagnifier::nextLine() {
    if (!m_canvas)
        return;
    m_advanceTimer.stop();
    const double lineStep = m_canvas->currentPaperLineStepWorld();
    double stepY = m_worldRect.height() * 0.58;
    if (lineStep > 4.0) {
        const int rows = std::max(1, int(std::round((m_worldRect.height() * 0.50) / lineStep)));
        stepY = rows * lineStep;
    }
    animateTargetTo(QPointF(m_lineStartX, m_worldRect.top() + stepY));
}

void EditorMagnifier::onStrokeStarted() {
    m_advanceTimer.stop();
    // Si una animación de avance seguía corriendo, completarla al destino en vez de congelarla a medias.
    if (m_slideAnim && m_slideAnim->state() == QAbstractAnimation::Running) {
        m_slideAnim->stop();
        m_worldRect.moveTopLeft(m_slideTo);
        ensureTargetVisibleOnCanvas();
        emit targetRectChanged();
    }
}

void EditorMagnifier::onStrokeMoved(double worldX) {
    if (!m_autoAdvance || m_worldRect.isEmpty()) {
        m_view->setPenInBlueZone(false);
        return;
    }
    const double blueLineX = m_worldRect.left() + m_worldRect.width() * kAutoMarginFraction;
    m_view->setPenInBlueZone(worldX >= blueLineX);
}

void EditorMagnifier::onStrokeFinished(double maxWorldX, bool wasEraser) {
    m_view->setPenInBlueZone(false);
    if (wasEraser || !m_autoAdvance || m_worldRect.isEmpty() || !m_canvas)
        return;
    const ToolType tool = m_canvas->tool();
    if (tool != ToolType::Pen && tool != ToolType::Ballpoint && tool != ToolType::Highlighter)
        return;
    if (maxWorldX >= m_worldRect.left() + m_worldRect.width() * kAutoMarginFraction)
        m_advanceTimer.start();
}

void EditorMagnifier::triggerAutoAdvance() {
    if (m_open && m_autoAdvance)
        advanceRight();
}

void EditorMagnifier::refresh() {
    if (isVisible()) {
        if (m_view->isInteracting())
            m_view->update();
        else
            m_view->invalidateBackdrop();
    }
}

void EditorMagnifier::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_view->applyTheme(dark);
    for (EditorIconButton* b : {m_prevBtn, m_nextBtn, m_zoomOutBtn, m_zoomInBtn, m_closeBtn})
        b->applyEditorTheme(dark);
    static_cast<ReturnLineButton*>(m_newlineBtn)->applyEditorTheme(dark);
    static_cast<AutoPillButton*>(m_autoBtn)->applyEditorTheme(dark);
    static_cast<HeightGripButton*>(m_heightBtn)->applyEditorTheme(dark);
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
    const int pad = 10;
    const int cy = (kHeaderH - 32) / 2;

    // Izquierda: cápsula segmentada Apple (‹ | › | ↵).
    m_prevBtn->move(pad, cy);
    m_nextBtn->move(pad + 34, cy);
    m_newlineBtn->move(pad + 68, cy);
    m_navCapsuleRect = QRect(pad, cy, 102, 32);

    // Derecha: cierre, altura ⇕, pastilla Auto/Manual y cápsula de zoom (− | 2.5× | +).
    int rx = width() - pad;
    rx -= 32;
    m_closeBtn->move(rx, cy);
    rx -= 8 + 32;
    m_heightBtn->move(rx, cy);

    const int autoW = std::max(68, m_autoBtn->sizeHint().width());
    rx -= 8 + autoW;
    m_autoBtn->setGeometry(rx, cy, autoW, 32);

    const int zoomCapW = 34 + 52 + 34;
    rx -= 8 + zoomCapW;
    m_zoomCapsuleRect = QRect(rx, cy, zoomCapW, 32);
    m_zoomOutBtn->move(rx, cy);
    m_zoomLabelRect = QRect(rx + 34, cy, 52, 32);
    m_zoomInBtn->move(rx + 34 + 52, cy);

    const int bottomMargin = m_dockedBottom ? 10 : kBottomGripH;
    m_view->setGeometry(pad, kHeaderH, std::max(100, width() - 2 * pad),
                        std::max(80, height() - kHeaderH - bottomMargin));
}

void EditorMagnifier::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    // Bordes finos Apple + sutil elevación cuando flota sobre la hoja.
    if (!m_dockedBottom) {
        p.fillRect(QRectF(0.0, 0.0, width(), 1.0), m_pal.border);
        p.fillRect(QRectF(0.0, height() - 1.0, width(), 1.0), m_pal.border);
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.checkOff);
        p.drawRoundedRect(QRectF((width() - 36.0) * 0.5, height() - 7.5, 36.0, 3.5), 1.75, 1.75);
    } else {
        p.fillRect(QRectF(0.0, 0.0, width(), 1.0), m_pal.border);
    }

    // Pastilla grabber central para arrastrar toda la regla verticalmente (doble toque alterna mitad ↔ abajo).
    const qreal grabW = m_draggingPos ? 54.0 : 46.0;
    const QColor grabCol = m_draggingPos ? m_pal.selectionBlue : m_pal.checkOff;
    p.setPen(Qt::NoPen);
    p.setBrush(grabCol);
    p.drawRoundedRect(QRectF((width() - grabW) * 0.5, (kHeaderH - 4.5) * 0.5, grabW, 4.5), 2.25, 2.25);

    // Cápsula segmentada izquierda (‹ | › | ↵).
    p.setPen(Qt::NoPen);
    p.setBrush(m_pal.fill1);
    p.drawRoundedRect(QRectF(m_navCapsuleRect), 12.0, 12.0);
    p.fillRect(QRectF(m_navCapsuleRect.left() + 34.0, m_navCapsuleRect.top() + 7.0, 1.0, m_navCapsuleRect.height() - 14.0), m_pal.border);
    p.fillRect(QRectF(m_navCapsuleRect.left() + 68.0, m_navCapsuleRect.top() + 7.0, 1.0, m_navCapsuleRect.height() - 14.0), m_pal.border);

    // Cápsula segmentada de zoom (− | 2.5× | +).
    p.setPen(Qt::NoPen);
    p.setBrush(m_pal.fill1);
    p.drawRoundedRect(QRectF(m_zoomCapsuleRect), 12.0, 12.0);
    p.fillRect(QRectF(m_zoomLabelRect.left(), m_zoomCapsuleRect.top() + 7.0, 1.0, m_zoomCapsuleRect.height() - 14.0), m_pal.border);
    p.fillRect(QRectF(m_zoomLabelRect.right() + 1.0, m_zoomCapsuleRect.top() + 7.0, 1.0, m_zoomCapsuleRect.height() - 14.0), m_pal.border);

    p.setFont(editorTabularFont(13.0, QFont::DemiBold));
    p.setPen(m_pal.text);
    p.drawText(QRectF(m_zoomLabelRect), Qt::AlignCenter, QStringLiteral("%1×").arg(m_zoom, 0, 'f', 1));
}

void EditorMagnifier::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        EditorGlassCard::mousePressEvent(event);
        return;
    }
    const qreal py = event->position().y();
    if (!m_dockedBottom && py >= height() - kBottomGripH) {
        m_resizingBottom = true;
        m_dragStartGlobalY = event->globalPosition().y();
        m_resizeStartHeight = height();
        setCursor(Qt::SizeVerCursor);
        event->accept();
        return;
    }
    if (py <= kHeaderH) {
        m_draggingPos = true;
        m_dragStartGlobalY = event->globalPosition().y();
        m_dragStartY = y();
        setCursor(Qt::ClosedHandCursor);
        update();
        event->accept();
        return;
    }
    EditorGlassCard::mousePressEvent(event);
}

void EditorMagnifier::mouseMoveEvent(QMouseEvent* event) {
    if (m_resizingBottom) {
        const int dy = int(std::lround(event->globalPosition().y() - m_dragStartGlobalY));
        emit heightDragRequested(m_resizeStartHeight + dy);
        event->accept();
        return;
    }
    if (m_draggingPos) {
        const int dy = int(std::lround(event->globalPosition().y() - m_dragStartGlobalY));
        emit positionDragRequested(m_dragStartY + dy);
        event->accept();
        return;
    }
    EditorGlassCard::mouseMoveEvent(event);
}

void EditorMagnifier::mouseReleaseEvent(QMouseEvent* event) {
    if (m_resizingBottom) {
        m_resizingBottom = false;
        unsetCursor();
        writeAppSetting(QStringLiteral("magnifier/height"), m_customHeight > 0 ? m_customHeight : height());
        event->accept();
        return;
    }
    if (m_draggingPos) {
        const bool wasTap = std::abs(event->globalPosition().y() - m_dragStartGlobalY) < 6.0;
        m_draggingPos = false;
        unsetCursor();
        if (wasTap) {
            const qint64 now = monoMs();
            if (m_lastHeaderTapMs > 0 && (now - m_lastHeaderTapMs) <= 340) {
                m_lastHeaderTapMs = 0;
                toggleMidScreenDock();
            } else {
                m_lastHeaderTapMs = now;
                persistPosition();
            }
        } else {
            m_lastHeaderTapMs = 0;
            persistPosition();
            ensureTargetVisibleOnCanvas();
        }
        update();
        event->accept();
        return;
    }
    EditorGlassCard::mouseReleaseEvent(event);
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
    const int handleH = tabletUi() ? 24 : kHandleH;
    const int handleW = tabletUi() ? 64 : kHandleW;
    const int borderPad = tabletUi() ? 7 : 4;
    const QRect geom = target.adjusted(-kFramePad, -(handleH + kFramePad), kFramePad, kFramePad);
    setGeometry(geom);
    m_frameRect = target.translated(-geom.topLeft());
    m_handleRect = QRect(m_frameRect.center().x() - handleW / 2,
                         m_frameRect.top() - handleH,
                         handleW, handleH);

    // Máscara hueca: solo el borde y el tirador superior capturan arrastres; el resto deja pasar eventos al lienzo.
    QRegion mask;
    const QRect outer = m_frameRect.adjusted(-borderPad, -borderPad, borderPad, borderPad);
    const QRect inner = m_frameRect.adjusted(borderPad, borderPad, -borderPad, -borderPad);
    mask += QRegion(outer) - QRegion(inner);
    mask += m_handleRect.adjusted(-borderPad, -2, borderPad, 4);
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
