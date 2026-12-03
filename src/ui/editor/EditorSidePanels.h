#pragma once

#include "engine/StickerLibrary.h"
#include "ui/editor/EditorTheme.h"

#include <QImage>
#include <QPixmap>
#include <QPointer>
#include <QString>
#include <QVector>

class QScrollArea;

namespace finily {

class CanvasWidget;

// Panel lateral izquierdo/derecho de Elementos e inserción (286 px).
class EditorElementsPanel : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorElementsPanel(CanvasWidget* canvas, QWidget* parent = nullptr);

    void setDropdownOpener(DropdownRequestFn fn);
    void setStickerStyle(StickerStyle style);
    StickerStyle stickerStyle() const { return m_style; }
    void syncFromCanvas();
    void applyEditorTheme(bool dark) override;

signals:
    void closeRequested();
    void insertImageRequested();
    void importPdfRequested();
    void libraryRequested(const QString& section);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void rebuildCategories();
    void rebuildGrid();
    void rebuildSlideBlocks();
    void layoutChildren();
    bool matchesCategory(const StickerTemplate& tpl) const;

    QPointer<CanvasWidget> m_canvas;
    DropdownRequestFn m_dropdownOpener;
    StickerStyle m_style = StickerStyle::CleanWithTitle;
    QString m_activeCategory = QStringLiteral("Todo");
    bool m_tablePickerOpen = false;
    int m_tableRows = 3;
    int m_tableCols = 4;

    EditorIconButton* m_closeBtn = nullptr;
    EditorSegControl* m_styleSeg = nullptr;
    EditorChipButton* m_imgBtn = nullptr;
    EditorChipButton* m_pdfBtn = nullptr;
    EditorChipButton* m_tableBtn = nullptr;
    QWidget* m_blocksSection = nullptr;

    QWidget* m_tableRow = nullptr;
    EditorIconButton* m_rowsMinus = nullptr;
    EditorIconButton* m_rowsPlus = nullptr;
    EditorIconButton* m_colsMinus = nullptr;
    EditorIconButton* m_colsPlus = nullptr;
    EditorChipButton* m_insertTableBtn = nullptr;

    EditorLineEdit* m_searchEdit = nullptr;
    QWidget* m_catRow = nullptr;
    QVector<EditorChipButton*> m_catChips;
    QScrollArea* m_scroll = nullptr;
    QWidget* m_gridHost = nullptr;
    EditorChipButton* m_exploreBtn = nullptr;
};

// Selector propio de plantillas 16:9, hijo directo de FloatingToolbar.
class EditorSlideLayoutPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorSlideLayoutPopover(QWidget* parent = nullptr);

    void openAbove(const QRect& anchorInParent, const QSize& bounds);
    void applyEditorTheme(bool dark) override;

signals:
    void layoutPicked(int kind);
    void visibilityChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    QRectF rowRect(int index) const;
    int m_hoverIndex = -1;
};

// Popover compacto para agregar N páginas en blanco (después de la actual o al final).
class EditorAddPagesPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorAddPagesPopover(QWidget* parent = nullptr);

    void openAbove(const QRect& anchorInParent, const QSize& bounds);
    void applyEditorTheme(bool dark) override;

signals:
    void addPagesRequested(int count, bool atEnd);
    void visibilityChanged();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void setCount(int n);

    int m_count = 3;
    EditorIconButton* m_minusBtn = nullptr;
    QLineEdit* m_countEdit = nullptr;
    EditorIconButton* m_plusBtn = nullptr;
    EditorChipButton* m_belowBtn = nullptr;
    EditorChipButton* m_endBtn = nullptr;
};

// Organizador en cuadrícula completa de todas las páginas (drag & drop + menú ⋯).
class EditorPagesGridOverlay : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorPagesGridOverlay(CanvasWidget* canvas, QWidget* parent = nullptr);

    void setDropdownOpener(DropdownRequestFn fn);
    void syncFromCanvas();
    void syncActivePageOnly();
    void applyEditorTheme(bool dark) override;

signals:
    void closeRequested();
    void pageDeletedToastRequested();
    void renamePageRequested(int index);
    void transientDismissRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void rebuildGrid();
    void layoutChildren();

    QPointer<CanvasWidget> m_canvas;
    DropdownRequestFn m_dropdownOpener;
    EditorChipButton* m_addBtn = nullptr;
    EditorIconButton* m_closeBtn = nullptr;
    QScrollArea* m_scroll = nullptr;
    QWidget* m_gridHost = nullptr;
};

// Panel lateral derecho de Páginas e Índice (228 px).
class EditorPagesPanel : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorPagesPanel(CanvasWidget* canvas, QWidget* parent = nullptr);

    void setDropdownOpener(DropdownRequestFn fn);
    void syncFromCanvas();
    void syncActivePageOnly();
    void applyEditorTheme(bool dark) override;
    EditorGlassCard* layoutPopoverCard() const { return m_layoutPopover; }
    EditorGlassCard* addPagesPopoverCard() const { return m_addPagesPopover; }
    QRect layoutButtonRect() const;
    QRect addMoreButtonRect() const;
    void startRenamePage(int index);

signals:
    void closeRequested();
    void gridOrganizerRequested();
    void pageDeletedToastRequested();
    void transientDismissRequested();
    void openPageInSplitRequested(int pageIndex);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void rebuildContent();
    void rebuildThumbnails();
    void rebuildIndexList();
    void layoutChildren();
    void addSlide();
    void openLayoutPicker();
    void openAddPagesPicker();
    void commitInlineRename(bool accept);
    void commitJumpEdit();
    void openPageActionsMenu(QWidget* anchor, int idx);

    QPointer<CanvasWidget> m_canvas;
    DropdownRequestFn m_dropdownOpener;
    EditorSegControl* m_tabSeg = nullptr;
    EditorIconButton* m_gridBtn = nullptr;
    EditorIconButton* m_closeBtn = nullptr;
    EditorIconButton* m_prevBtn = nullptr;
    QLineEdit* m_jumpEdit = nullptr;
    EditorIconButton* m_nextBtn = nullptr;
    QWidget* m_renameBar = nullptr;
    EditorLineEdit* m_renameEdit = nullptr;
    EditorIconButton* m_renameOkBtn = nullptr;
    EditorIconButton* m_renameCancelBtn = nullptr;
    QScrollArea* m_scroll = nullptr;
    QWidget* m_listHost = nullptr;
    EditorChipButton* m_addPageBtn = nullptr;
    EditorChipButton* m_addMoreBtn = nullptr;
    EditorChipButton* m_layoutBtn = nullptr;
    EditorChipButton* m_bookmarkNowBtn = nullptr;
    EditorSlideLayoutPopover* m_layoutPopover = nullptr;
    EditorAddPagesPopover* m_addPagesPopover = nullptr;
    int m_tabIndex = 0; // 0 = Páginas, 1 = Índice
    int m_renamingPageIdx = -1;
    int m_lastSlideLayout = 1; // SlideLayoutKind::ProblemHalfBoard
    bool m_presentation = false;
};

} // namespace finily
