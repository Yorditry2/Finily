#pragma once

#include "core/Types.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorTheme.h"

#include <QColor>
#include <QPointer>
#include <QPoint>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QVector>

#include <functional>

class QTimer;

namespace finily {

class CanvasWidget;

struct EditorTabItem {
    QString title;
    bool isBoard = false;
    bool isPdf = false;
    bool dirty = false;
    bool active = false;
    int side = -1; // vista dividida: 0 = lado izquierdo, 1 = derecho
    QString filePath;
};

// Menú desplegable propio (sin Qt::Popup / QMenu) para pestañas, exportar, ⋯ Más y selectores.
class EditorDropdownMenu : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorDropdownMenu(QWidget* parent = nullptr);

    void openMenu(const QVector<EditorDropdownItem>& items,
                  const QRect& anchor, // de ancho 1: un punto suelto
                  const QSize& bounds,
                  std::function<void(int id)> callback);

signals:
    void menuClosed();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QVector<QRectF> rowRects() const;

    QVector<EditorDropdownItem> m_items;
    std::function<void(int)> m_callback;
    int m_hoverIndex = -1;
    int m_menuWidth = 236;
};

// Etiqueta flotante propia de Finily (cero QToolTip/xdg_popup del sistema).
class EditorTooltipPill : public QWidget {
    Q_OBJECT

public:
    explicit EditorTooltipPill(QWidget* parent = nullptr);

    void applyEditorTheme(bool dark);
    void scheduleShow(const QString& text, const QRect& anchorInParent, bool preferAbove = false, bool beside = false);
    void hideTooltip();

signals:
    void visibilityChanged();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void revealNow();
    void updatePositionAndSize();

    EditorPalette m_pal;
    bool m_dark = false;
    QString m_text;
    QString m_elidedText;
    QRect m_anchor;
    bool m_preferAbove = false;
    bool m_beside = false; // barra vertical: al lado, para no tapar el botón siguiente
    QTimer* m_delayTimer = nullptr;
    QTimer* m_leaveTimer = nullptr;
};

// Quita lo que Qt saca con el estilo del escritorio: sus avisos cuadrados se cambian por la píldora propia,
// y el menú gris de los campos de texto no sale (Ctrl+C, Ctrl+V y Ctrl+Z siguen igual).
class AppTooltips final : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QPointer<EditorTooltipPill> m_pill;
    QPointer<QWidget> m_owner;
};

// Barra superior tipo navegador:
// - Modo Top (84 px): Fila 1 (Inicio + pestañas + pantalla completa) + Fila 2 (herramientas, grosores, colores, utilidades).
// - Modo Left / Float (38 px): Fila 1 + utilidades integradas a la derecha.
class EditorTopBar : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorTopBar(QWidget* parent = nullptr);

    void refreshLook() { rebuildHits(); update(); } // cambió el tamaño o el modo de las barras
    void setOpenDocsMode(int mode); // 0 = Solo el actual (título + menú), 1 = Todos (pestañas)
    int openDocsMode() const { return m_openDocsMode; }

    void setTabs(const QVector<EditorTabItem>& tabs);
    const QVector<QRect>& islands() const { return m_islands; }
    QRect freeSpan() const; // el hueco entre las islas; vacío si van juntas
    QRect titleButtonRect() const;
    QRect splitButtonRect() const;
    void setSplitViewOpen(bool open);
    void setMagnifierOpen(bool open);
    void setLayersOpen(bool open);
    void syncFromCanvas(CanvasWidget* canvas);
    void applyEditorTheme(bool dark) override;

    void startInlineRenameActiveTab();

    QRect paperButtonRect() const;
    QRect layersButtonRect() const;

signals:
    void undoRequested();
    void redoRequested();
    void homeRequested();
    void titleMenuRequested(const QRect& anchorRect);
    void renameStarted();
    void addTabRequested(const QRect& anchorRect);
    void closeTabRequested(int index);
    void tabSelected(int index);
    void tabRenamed(int index, const QString& newTitle);
    void tabMenuRequested(int index, const QPoint& globalPos);
    // Una pestaña sale de la barra arrastrada; dropped: se soltó ahí.
    void tabDragged(int index, const QPoint& globalPos, bool dropped);
    void paperRequested(const QRect& anchorRect);
    void splitViewToggled();
    void exportRequested(const QRect& anchorRect);
    void gearRequested();
    void pagesRequested(const QRect& anchorRect); // tableta
    void layersRequested(const QRect& anchorRect); // tableta
    void magnifierRequested();
    void moreRequested(const QRect& anchorRect);
    void swipedUp(); // tableta: esconderla
    void tooltipRequested(const QString& text, const QRect& anchorInParent, bool preferAbove = false);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void paintBar(QPainter& p);
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void startInlineRename(int tab);
    enum class HitKind {
        None, Home, TitleMenu, Tab, TabClose, NewTab,
        WinMinimize, WinMaximize, WinClose,
        Undo, Redo, Paper, Split, Export, Gear, Magnifier, Layers, Pages, More
    };
    struct HitItem {
        QRectF rect;
        HitKind kind = HitKind::None;
        int index = 0;
        QString iconName;
        QString label;
    };

    void rebuildHits();
    int hitIndexAt(const QPointF& pos) const;
    void finishInlineRename(bool accept);
    bool showWindowControls() const;
    static WindowControl windowControl(HitKind kind);

    int m_openDocsMode = 0; // 0 = Solo el actual, 1 = Todos
    QVector<QRect> m_islands;
    QVector<EditorTabItem> m_tabs;
    QVector<HitItem> m_hits;
    int m_hoverHit = -1;
    QVector<int> tabOrder() const; // las dos de la vista dividida van juntas, como se ven abajo
    int m_pressedTab = -1;
    bool m_draggingTab = false;
    QPointF m_tabPressPos;

    bool m_splitViewOpen = false;
    bool m_magnifierOpen = false;
    bool m_layersOpen = false;
    bool m_canUndo = false;
    bool m_canRedo = false;

    EditorLineEdit* m_renameEdit = nullptr;
    int m_renamingTab = -1;
    bool m_skipRelease = false;
    QPointF m_pressPos;
};

// Menú desplegable del título del documento (documentos abiertos + crear o abrir otro).
class EditorDocsPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorDocsPopover(QWidget* parent = nullptr);

    void configure(const QVector<EditorTabItem>& tabs);
    // Elegir un documento de la biblioteca. `sameLabel` vacío: sin la fila «otra parte de este mismo».
    void configurePicker(const QString& title, const QString& sameLabel, const QVector<EditorTabItem>& docs,
                         bool canCreate = false);
    void applyEditorTheme(bool dark) override;

signals:
    void samePicked();
    void documentPicked(const QString& path);
    void tabSelected(int index);
    void closeTabRequested(int index);
    void openAnotherRequested();
    void createRequested(finily::DocumentKind kind);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    struct DocRow {
        EditorTabItem item;
        QImage preview;
        QColor bg;
    };
    void rebuildLayout();
    QRectF listClipRect() const;
    QRectF rowRect(int idx) const;
    QRectF closeRect(int idx) const;
    QRectF footerRect(int idx) const;
    int footerAt(const QPointF& pos) const;
    void loadRows(const QVector<EditorTabItem>& items);
    QRectF sameRect() const;
    qreal createTop() const;
    qreal listTop() const;
    bool rowsClose() const { return !m_picking && m_rows.size() > 1; }

    bool m_picking = false;
    QString m_title;
    QString m_sameLabel;
    QVector<DocRow> m_rows;
    qreal m_scroll = 0.0;
    qreal m_maxScroll = 0.0;
    // Filas fijas: crear y abrir.
    enum class Footer { Board, Notebook, OpenAnother };
    QVector<Footer> m_footer;
    int m_hoverRow = -1; // -1 nada, 0..N-1 fila, -3 «este mismo», -10-i fila fija
    int m_hoverClose = -1;
};

// Cápsula inferior derecha: páginas (cuando el documento tiene páginas) y zoom (− % +).
class EditorPageCapsule : public EditorGlassCard {
    Q_OBJECT

public:
    void setBare(bool bare); // dentro de una barra fija no lleva su propia pastilla
    explicit EditorPageCapsule(QWidget* parent = nullptr);

    void setPageInfo(int current, int count, bool splitView = false);
    void setZoomPercent(int percent);
    void setReturnPage(int pageIndex);
    bool hasReturnPage() const { return m_returnPage >= 0; }
    void applyEditorTheme(bool dark) override;

signals:
    void prevPageRequested();
    void nextPageRequested();
    void returnPageRequested(int pageIndex);
    void pagesPanelRequested(const QRect& anchor);
    void zoomOutRequested();
    void zoomResetRequested();
    void zoomInRequested();
    void tooltipRequested(const QString& text, const QRect& anchorInParent, bool preferAbove = false);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    enum class Part { None, Return, Prev, PageBtn, Next, ZoomOut, ZoomReset, ZoomIn };
    struct Zone {
        Part part = Part::None;
        QRectF rect;
        bool enabled = true;
    };
    void rebuildZones();
    int zoneIndexAt(const QPointF& pos) const;
    QString returnLabel() const;

    int m_current = 1;
    int m_count = 1;
    int m_zoomPercent = 100;
    bool m_splitView = false;
    int m_returnPage = -1; // >= 0: «↩ Pág. N», en una hoja de apuntes o tras seguir un enlace
    QVector<Zone> m_zones;
    bool m_bare = false;
    qreal m_sepX = -1.0;
    int m_hoverIdx = -1;
};

// Píldora temporal de zoom en tableta (Apple HIG): % + centrar + bloquear zoom.
class EditorZoomPill : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorZoomPill(QWidget* parent = nullptr);

    void showBriefly(int percent, bool locked);
    void setState(int percent, bool locked);
    void hideNow();
    void applyEditorTheme(bool dark) override;

signals:
    void fitRequested();
    void lockToggled();
    void visibilityChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void updateGeometryForText();
    QRectF fitRect() const;
    QRectF lockRect() const;

    int m_percent = 100;
    bool m_locked = false;
    int m_hoverZone = 0; // 0 ninguno, 1 ajustar, 2 candado
    QTimer* m_hideTimer = nullptr;
};

} // namespace finily
