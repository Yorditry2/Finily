#pragma once

#include "core/Types.h"
#include "ui/editor/EditorTheme.h"

#include <QWidget>

#include <functional>

namespace finily {

// Lo que ocupan abajo los botones al reproducir en la tableta.
inline constexpr int kPlayRoom = 88;

// Cápsula mínima para presentar en tableta: pluma, láser, borrador, cambio de página, contraer y salir.
class EditorPresentPill : public QWidget {
public:
    explicit EditorPresentPill(QWidget* parent = nullptr);

    std::function<void(ToolType)> onSelectTool;
    std::function<void(int)> onPageStep;
    std::function<void()> onExit;
    std::function<void()> onLayoutChanged;

    void applyEditorTheme(bool dark);
    void syncState(ToolType tool, int page, int totalPages);
    void setCollapsed(bool collapsed);

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;

private:
    void updateSize();
    static QRectF slotRect(int i);
    static QRectF prevRect();
    static QRectF nextRect();
    static QRectF collapseRect();
    static QRectF exitRect();

    EditorPalette m_pal;
    bool m_dark = false;
    bool m_collapsed = false;
    ToolType m_tool = ToolType::Pen;
    int m_page = 0;
    int m_totalPages = 1;
};

// Mientras los alumnos miran: atrás, siguiente, pausa, volver a empezar la página y terminar.
class AudiencePill : public QWidget {
public:
    enum Action { Previous, Next, Pause, Zoom, Order, Restart, Close, kCount };

    explicit AudiencePill(QWidget* parent);

    std::function<void(Action)> onAction;

    static QRectF buttonRect(int action);

    void applyEditorTheme(bool dark);
    void setPaused(bool paused);
    void setZoomed(bool zoomed);

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;

private:
    static int actionAt(const QPointF& at);

    EditorPalette m_pal;
    bool m_paused = false;
    bool m_zoomed = false;
};

// El hueco donde caería una barra al soltarla.
class DockHint : public QWidget {
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent*) override;
};

// Lo que queda de la barra de arriba al esconderla: tocarla o deslizarla hacia abajo la trae.
class TopLine : public QWidget {
public:
    explicit TopLine(QWidget* parent);
    std::function<void()> onPulled;

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent*) override;
};

} // namespace finily
