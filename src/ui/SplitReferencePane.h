#pragma once

#include "core/Types.h"
#include "ui/editor/EditorTheme.h"

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

class QLineEdit;
class QScrollArea;

namespace finily {

class CanvasWidget;

// Separador vertical arrastrable entre el lienzo y el visor de comparación.
// Doble clic restablece la división 50/50.
class SplitDividerHandle : public QWidget {
    Q_OBJECT

public:
    explicit SplitDividerHandle(QWidget* parent = nullptr);

    void applyEditorTheme(bool dark);
    void setDeskColor(const QColor& color);

signals:
    void draggedToParentX(int parentX);
    void resetRatioRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    bool m_dark = false;
    EditorPalette m_pal;
    QColor m_deskColor{"#e4e7ee"};
    bool m_hovered = false;
    bool m_dragging = false;
};

// Panel de comparación ligero (Vista dividida):
// - Muestra otra página del mismo cuaderno/PDF (0 RAM extra, comparte PdfPageCache)
//   o cualquier otro PDF externo (importación diferida).
// - Zoom y desplazamiento independientes, selector visual de páginas e índice,
//   enlaces clicables y botón «Editar aquí» que traslada el CanvasWidget real a este lado.
class SplitReferencePane : public QWidget {
    Q_OBJECT

public:
    enum class SourceKind {
        SameDocument,
        ExternalPdf
    };

    explicit SplitReferencePane(CanvasWidget* canvas, QWidget* parent = nullptr);
    ~SplitReferencePane() override;

    SourceKind sourceKind() const { return m_source; }
    int pageIndex() const { return m_pageIndex; }
    int pageCount() const;
    QString externalPdfPath() const { return m_externalPdfPath; }
    const QVector<PageData>& externalPages() const { return m_externalPages; }
    Viewport currentViewport() const { return m_vp; }
    void setViewport(const Viewport& vp);

    void setTopBarInset(int px);
    void applyEditorTheme(bool dark);
    void showSameDocumentPage(int index);
    bool openExternalPdf(const QString& pdfPath);
    void setExternalPages(const QString& labelPath, QVector<PageData> pages, int initialPage = 0);
    void syncFromCanvas();
    void fitPageToView();

signals:
    void closeRequested();
    void swapRequested();
    void activateEditHereRequested();
    void openExternalPdfRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;

private:
    const PageData* activePage() const;
    QRectF activeSheetRect(const PageData& page) const;
    QPointF screenToWorld(const QPointF& screen) const;
    void invalidateCache();
    void rebuildCache();
    void layoutControls();
    void updateControlsUi();
    void goToPage(int index);
    void commitPageJump();
    void toggleIndexPopup();
    void rebuildIndexPopup();
    void closeIndexPopup();
    void clearIndexPopupWidgets();
    void cancelActivePointer();
    void beginPan(const QPointF& screenPos);
    void movePan(const QPointF& screenPos);
    void endPan(const QPointF& screenPos);
    bool tryActivateLinkAt(const QPointF& world);

    QPointer<CanvasWidget> m_canvas;
    SourceKind m_source = SourceKind::SameDocument;
    int m_pageIndex = 0;
    QString m_externalPdfPath;
    QVector<PageData> m_externalPages;
    Viewport m_vp;
    bool m_userZoomed = false;

    bool m_dark = false;
    EditorPalette m_pal;
    int m_topBarInset = 88;

    // Caché estática del panel de comparación (se libera al cerrar)
    QImage m_cache;
    Viewport m_cacheVp;
    bool m_cacheDirty = true;

    // Estado de navegación táctil / ratón
    bool m_panning = false;
    bool m_tabletDown = false;
    QPointF m_panStartScreen;
    QPointF m_panStartVp;

    // Barra flotante compacta del visor
    EditorGlassCard* m_bar = nullptr;
    EditorChipButton* m_sourceBtn = nullptr;
    EditorChipButton* m_notesBtn = nullptr;
    EditorIconButton* m_prevBtn = nullptr;
    QLineEdit* m_pageEdit = nullptr;
    EditorIconButton* m_nextBtn = nullptr;
    EditorChipButton* m_indexBtn = nullptr;
    EditorChipButton* m_editHereBtn = nullptr;
    EditorChipButton* m_swapBtn = nullptr;
    EditorIconButton* m_closeBtn = nullptr;

    // Popover desplegable de Páginas (miniaturas) e Índice
    EditorGlassCard* m_indexCard = nullptr;
    EditorSegControl* m_indexTabSeg = nullptr;
    int m_indexTab = 0; // 0 = Páginas (miniaturas), 1 = Índice
    QScrollArea* m_indexScroll = nullptr;
    QWidget* m_indexHost = nullptr;
};

} // namespace finily
