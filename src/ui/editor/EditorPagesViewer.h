#pragma once

#include "ui/editor/EditorTheme.h"

#include <QPointer>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <functional>

namespace finily {

class CanvasWidget;
class PagesGrid;
class TopicsNav;

// Visor de páginas a pantalla del editor: cuadrícula para verlas todas, cambiarlas de lugar, marcarlas,
// verlas por temas y actuar sobre varias a la vez. Solo pinta y dibuja lo que está a la vista.
class EditorPagesViewer : public QWidget {
    Q_OBJECT

public:
    explicit EditorPagesViewer(CanvasWidget* canvas, QWidget* parent = nullptr);
    ~EditorPagesViewer() override;

    void setDropdownOpener(DropdownRequestFn fn);
    void openViewer();
    void syncFromCanvas();     // cambió la lista de páginas
    void syncActivePageOnly(); // cambió la página actual
    void applyEditorTheme(bool dark);
    bool handleEscape(); // deja de elegir o de escribir un nombre; false si ya no queda nada que cerrar

    void setFilter(int filter); // 0 = todas, 1 = marcadas, 2 = índice
    void setSelecting(bool on);
    void undoLast(); // lo último que se ofreció deshacer
#ifdef FINILY_DEV_SNAPSHOTS
    void probe(QStringList& log);
    void measure(QStringList& log);
    void selectForSnapshot(const QVector<int>& pages);
    void dragForSnapshot(int from, int over, bool drop);
#endif

signals:
    void closeRequested();
    void openPageInSplitRequested(int pageIndex);
    void transientDismissRequested(); // se desplazó la lista: el menú abierto ya no señala a nada
    void undoOffered(const QString& text); // vacío: retirar el aviso

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    // Píldoras de la cabecera.
    struct HeadButton {
        enum Look { Plain, Dark, Danger };
        QString id;
        QString icon;
        QString label;
        Look look = Plain;
        bool enabled = true;
        QRectF box;
    };

    void layoutChildren();
    int headButtonAt(const QPointF& pos) const;
    void runAction(const QString& id);
    void openPageMenu(int page, const QRect& anchorInGrid);
    void startNaming(int page);
    void commitNaming(bool accept);
    void movePages(QVector<int> pages, int destination);
    void duplicatePages(const QVector<int>& pages);
    void deletePages(const QVector<int>& pages);
    void setMarks(const QVector<int>& pages, bool marked);
    void setPageName(int page, const QString& name);
    void addPage(int index);
    void offerUndo(const QString& message, std::function<void()> undo);

    QPointer<CanvasWidget> m_canvas;
    DropdownRequestFn m_dropdownOpener;
    EditorPalette m_pal;
    bool m_dark = false;

    QVector<HeadButton> m_head;
    int m_headPressed = -1;
    QRectF m_titleBox;
    EditorSegControl* m_filterSeg = nullptr;
    EditorSearchField* m_search = nullptr;
    PagesGrid* m_grid = nullptr;
    TopicsNav* m_nav = nullptr;
    EditorLineEdit* m_nameEdit = nullptr;
    QWidget* m_menuAnchor = nullptr;
    int m_namingPage = -1;
    uint64_t m_document = 0; // sesión del documento que se está viendo

    QString m_undoText;
    std::function<void()> m_undo;
};

} // namespace finily
