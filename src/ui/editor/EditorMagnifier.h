#pragma once

#include "ui/editor/EditorTheme.h"

#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QTimer>
#include <QWidget>

class QVariantAnimation;

namespace finily {

class CanvasWidget;
class EditorIconButton;
class EditorPillButton;
class MagnifierWritingView;

// Lupa para escribir (regla de ancho completo en la parte inferior): escribes con presión real
// mientras un marco azul arrastrable en la página muestra qué zona se está ampliando.
class EditorMagnifier : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorMagnifier(CanvasWidget* canvas, QWidget* parent = nullptr);

    void openAtDefault();
    void closeMagnifier();
    bool isOpen() const { return m_open; }

    int preferredHeight(int hostHeight) const;
    void setPreferredHeight(int height);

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
    void onStrokeFinished(double maxWorldX, bool wasEraser);
    void triggerAutoAdvance();

    QPointer<CanvasWidget> m_canvas;
    MagnifierWritingView* m_view = nullptr;
    EditorIconButton* m_prevBtn = nullptr;
    EditorIconButton* m_nextBtn = nullptr;
    EditorIconButton* m_newlineBtn = nullptr;
    EditorIconButton* m_zoomOutBtn = nullptr;
    EditorIconButton* m_zoomInBtn = nullptr;
    EditorPillButton* m_autoBtn = nullptr;
    EditorIconButton* m_closeBtn = nullptr;

    QRectF m_worldRect;
    double m_zoom = 2.5;
    double m_lineStartX = 0.0;
    bool m_autoAdvance = true;
    bool m_open = false;
    int m_customHeight = 0;
    bool m_resizingHeight = false;
    qreal m_resizeStartGlobalY = 0.0;
    int m_resizeStartHeight = 0;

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
