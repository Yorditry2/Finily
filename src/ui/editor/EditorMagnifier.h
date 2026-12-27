#pragma once

#include "ui/editor/EditorTheme.h"

#include <QPointF>
#include <QPointer>
#include <QRect>
#include <QRectF>
#include <QTimer>
#include <QWidget>

class QVariantAnimation;

namespace finily {

class CanvasWidget;
class EditorIconButton;
class MagnifierWritingView;

// Lupa para escribir (regla Apple de ancho completo acoplable abajo o arrastrable verticalmente):
// escribes con presión real mientras un marco azul arrastrable en la página muestra qué zona se amplía.
class EditorMagnifier : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorMagnifier(CanvasWidget* canvas, QWidget* parent = nullptr);

    void openAtDefault();
    void closeMagnifier();
    bool isOpen() const { return m_open; }

    int preferredHeight(int hostHeight) const;
    void setPreferredHeight(int height);
    bool isDockedBottom() const { return m_dockedBottom; }
    int preferredY(int hostHeight, int minY, int magHeight) const;
    void setPreferredY(int y, int hostHeight, int minY);

    QRectF targetWorldRect() const { return m_worldRect; }
    void setTargetCenterWorld(const QPointF& center);
    double zoom() const { return m_zoom; }
    void setZoom(double zoom);

    void advanceRight();
    void advanceLeft();
    void nextLine();
    void refresh();
    void applyEditorTheme(bool dark) override;

signals:
    void closed();
    void targetRectChanged();
    void heightDragRequested(int newHeight);
    void positionDragRequested(int newY);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void layoutControls();
    void updateWorldRectSize(bool keepCenter);
    void ensureTargetVisibleOnCanvas();
    void animateTargetTo(const QPointF& targetTopLeft);
    void clampTargetToSheet(QRectF& rect) const;
    void onStrokeStarted();
    void onStrokeMoved(double worldX);
    void onStrokeFinished(double maxWorldX, bool wasEraser);
    void triggerAutoAdvance();
    void persistPosition() const;
    void cyclePresetHeight();
    void toggleMidScreenDock();

    QPointer<CanvasWidget> m_canvas;
    MagnifierWritingView* m_view = nullptr;
    EditorIconButton* m_prevBtn = nullptr;
    EditorIconButton* m_nextBtn = nullptr;
    QWidget* m_newlineBtn = nullptr;
    EditorIconButton* m_zoomOutBtn = nullptr;
    EditorIconButton* m_zoomInBtn = nullptr;
    QWidget* m_autoBtn = nullptr;
    QWidget* m_heightBtn = nullptr;
    EditorIconButton* m_closeBtn = nullptr;

    QRect m_navCapsuleRect;
    QRect m_zoomCapsuleRect;
    QRect m_zoomLabelRect;

    QRectF m_worldRect;
    double m_zoom = 2.5;
    double m_lineStartX = 0.0;
    bool m_autoAdvance = true;
    bool m_open = false;
    int m_customHeight = 0;
    bool m_dockedBottom = true;
    double m_yFraction = 1.0;

    bool m_draggingPos = false;
    bool m_resizingHeight = false;
    bool m_resizingBottom = false;
    qreal m_dragStartGlobalY = 0.0;
    int m_dragStartY = 0;
    int m_resizeStartHeight = 0;
    qint64 m_lastHeaderTapMs = 0;

    QTimer m_advanceTimer;
    QVariantAnimation* m_slideAnim = nullptr;
    QPointF m_slideFrom;
    QPointF m_slideTo;
};

// Marco azul arrastrable sobre la hoja principal que refleja la zona visible en la lupa.
class MagnifierTargetFrame : public QWidget {
    Q_OBJECT

public:
    explicit MagnifierTargetFrame(QWidget* parent = nullptr);

    void syncFrom(EditorMagnifier* mag, CanvasWidget* canvas);
    void applyEditorTheme(bool dark);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;

private:
    QPointer<EditorMagnifier> m_mag;
    QPointer<CanvasWidget> m_canvas;
    QRect m_frameRect; // en coords locales del widget
    QRect m_handleRect;
    bool m_dragging = false;
    QPointF m_dragStartGlobal;
    QPointF m_dragStartCenterWorld;
    EditorPalette m_pal;
};

} // namespace finily
