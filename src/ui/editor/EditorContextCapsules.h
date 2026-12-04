#pragma once

#include "ui/editor/EditorTheme.h"

#include <QColor>
#include <QPointF>
#include <QPointer>
#include <QRect>
#include <QVector>

#include <functional>

class QHBoxLayout;
class QVBoxLayout;
class QVariantAnimation;

namespace finily {

class CanvasWidget;

// Popover de Fuente para Cápsula de Texto T1 (DESIGN §7.7): filas de 40 px, cada una escrita en su fuente.
class EditorFontPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorFontPopover(QWidget* parent = nullptr);

    void openAbove(const QRect& anchorInParent, const QSize& bounds, int activeFamilyIdx);
    void closePopover();
    void applyEditorTheme(bool dark) override;

signals:
    void fontPicked(int familyIdx);
    void visibilityChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;

private:
    QRectF rowRect(int idx) const;
    int maxScrollOffset() const;

    int m_activeIdx = 0;
    int m_hoverIdx = -1;
    qreal m_openT = 1.0;
    int m_scrollOffset = 0;
    int m_scrollTarget = 0;
    QVariantAnimation* m_openAnim = nullptr;
    QVariantAnimation* m_scrollAnim = nullptr;
};

// Popover compacto de relleno + opacidad para Rectángulo de Figuras (hijo directo de FloatingToolbar).
class EditorRectFillPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorRectFillPopover(QWidget* parent = nullptr);

    void openAbove(const QRect& anchorInParent, const QSize& bounds,
                   const QVector<QColor>& palette, const QColor& currentFill,
                   const QColor& fallbackBorder, double currentOpacity);
    void closePopover();
    void applyEditorTheme(bool dark) override;

signals:
    void fillChanged(const QColor& color, double opacity, bool recordUndo);
    void visibilityChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;

private:
    QRectF swatchRect(int idx) const; // 0 = sin relleno, 1..N = colores
    QRectF sliderRect() const;
    void applySliderAt(qreal x, bool recordUndo);

    QVector<QColor> m_palette;
    QColor m_fillColor;
    QColor m_fallbackBorder;
    double m_opacity = 0.22;
    int m_hoverSwatch = -1;
    bool m_draggingOp = false;
};

// Menú «⋯ Más» P1 (DESIGN §7.6): accesos propios, hijo directo de FloatingToolbar.
class EditorSelectionMoreMenu : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorSelectionMoreMenu(CanvasWidget* canvas, QWidget* parent = nullptr);

    void openAbove(const QRect& moreBtnInParent, const QSize& bounds);
    void closeMenu();
    void applyEditorTheme(bool dark) override;

signals:
    void closed();
    void visibilityChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;
    void mouseReleaseEvent(QMouseEvent* e) override;

private:
    enum class HitId { None, Cut, Copy, FlipH, FlipV, Front, Back, Group, Lock, Base };
    struct Zone { HitId id; QRectF rect; QString tip; };

    QVector<Zone> zones() const;
    int menuHeight() const;
    bool actionEnabled(HitId id) const;
    HitId hitAt(const QPointF& pos, QString* outTip = nullptr) const;

    QPointer<CanvasWidget> m_canvas;
    HitId m_hover = HitId::None;
    qreal m_openT = 1.0;
    QVariantAnimation* m_openAnim = nullptr;
};

// Cápsula contextual adaptativa C3 «dos pisos» (DESIGN §7.5):
// contenedor transparente con dos EditorGlassCard apiladas (piso superior de variantes + piso inferior común).
class EditorContextCapsule : public QWidget {
    Q_OBJECT

public:
    explicit EditorContextCapsule(CanvasWidget* canvas, QWidget* parent = nullptr);

    void setDropdownOpener(DropdownRequestFn fn);
    void syncFromCanvas();
    void applyEditorTheme(bool dark);
    void closeMoreMenu();
    void closeFontPopover();
    void closeRectFillPopover();

    EditorGlassCard* topCard() const { return m_topCard; }
    EditorGlassCard* bottomCard() const { return m_bottomCard; }
    EditorGlassCard* moreMenuCard() const { return m_moreMenu; }
    EditorGlassCard* fontPopoverCard() const { return m_fontPopover; }
    EditorGlassCard* rectFillPopoverCard() const { return m_rectFillPopover; }

signals:
    void vectorizeRequested();
    void extractLatexRequested();
    void digitizeProblemRequested();
    void fillColorRequested(const QRect& anchorRect);
    void selectionColorRequested(const QRect& anchorRect);
    void elementSaved();
    void layoutChanged();
    void moreMenuVisibilityChanged();
    void fontPopoverVisibilityChanged();
    void rectFillPopoverVisibilityChanged();
    void transientPopoverAboutToOpen();

private:
    void clearLayout(QHBoxLayout* lay);
    void playRevealAnimation(bool hasTop);

    QPointer<CanvasWidget> m_canvas;
    DropdownRequestFn m_dropdownOpener;
    EditorGlassCard* m_topCard = nullptr;
    EditorGlassCard* m_bottomCard = nullptr;
    EditorSelectionMoreMenu* m_moreMenu = nullptr;
    EditorFontPopover* m_fontPopover = nullptr;
    EditorRectFillPopover* m_rectFillPopover = nullptr;
    QPointer<EditorIconButton> m_moreBtn;
    std::function<void(const QColor&)> m_updateSwatchColor;
    std::function<void(const QColor&, double)> m_updateRectFillSwatch;
    QHBoxLayout* m_topLayout = nullptr;
    QHBoxLayout* m_bottomLayout = nullptr;
    QVariantAnimation* m_revealAnim = nullptr;
    QWidget* m_pizzaIconWidget = nullptr;
    bool m_dark = false;
    EditorPalette m_pal;
    bool m_draggingSlider = false;
    bool m_variantsOpen = false;
    QString m_lastSignature;
};

// Cápsula de marcas geométricas en arista + «Resaltar tramo» con el color activo.
class EditorEdgeMarkCapsule : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorEdgeMarkCapsule(CanvasWidget* canvas, QWidget* parent = nullptr);

    void showAtWorldPoint(const QPointF& worldPos, const QColor& activeColor);
    void applyEditorTheme(bool dark) override;

signals:
    void visibilityChanged();

private:
    QPointer<CanvasWidget> m_canvas;
    QPointF m_worldPos;
    QColor m_activeColor{"#FACC15"};
    QVector<EditorIconButton*> m_markBtns;
    EditorChipButton* m_highlightBtn = nullptr;
};

} // namespace finily
