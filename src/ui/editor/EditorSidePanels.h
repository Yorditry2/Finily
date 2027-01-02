#pragma once

#include "engine/ElementsLibrary.h"
#include "ui/editor/EditorTheme.h"

#include <QPixmap>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

namespace finily {

class CanvasWidget;
class ElementsView;
class ElementsThumbs;

// Elementos: carpetas con lo que se pone una y otra vez. Un toque lo pone en la hoja.
// Aguanta cientos: solo se pinta lo visible y las miniaturas se crean al verse.
class EditorElementsPanel : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorElementsPanel(CanvasWidget* canvas, QWidget* parent = nullptr);
    ~EditorElementsPanel() override;

    void setDropdownOpener(DropdownRequestFn fn);
    void prepareToOpen(); // en la última carpeta y sin nada a medias
    QString folder() const { return m_folder; }
    void openFolder(const QString& path);
    bool goBack(); // un paso atrás; false si ya no queda más que cerrar
    void refresh(); // relee la carpeta
    void search(const QString& text); // como escribir en el buscador
    void focusSearch();
    void startPicking(const QStringList& picked = {});
    void startMove(const QStringList& paths);   // a elegir la carpeta de destino
    void startNaming(const QString& path);      // vacío: una carpeta nueva
    void applyEditorTheme(bool dark) override;
    // Dónde poner lo que se inserta (en el lienzo), para que el panel no lo tape. `nth` cuenta los ya puestos.
    void setDropPoint(std::function<QPointF(int nth)> fn) { m_dropPoint = std::move(fn); }
    bool isPlacing() const { return m_placing; }

signals:
    void closeRequested();
    void storeRequested(); // la Tienda está en el Inicio
    void removed(const elements::Removed& what);
    void message(const QString& text);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    enum class Mode { Use, Pick, Move };
    enum Action { Back = 1, Edit, Done, Add, Store, MovePicked, RenamePicked, RemovePicked, CancelMove, MoveHere };
    struct Button { // pintado: la cabecera y el pie
        Action action;
        QRectF rect;
        QString text;
        bool on = true;
    };
    QVector<Button> buttons() const;
    void press(Action action);

    bool searching() const;
    void setMode(Mode mode);
    void rebuild();
    void relayout();
    void tapped(const QString& path, bool folder);
    void place(const QString& path);
    void openItemMenu(const QString& path, const QRect& rectInPanel);
    void openAddMenu(const QRect& rectInPanel);
    void addImages();
    void finishNaming();
    void stopNaming();
    void placeName(); // el campo, sobre el nombre que se está escribiendo
    void removeItems(const QStringList& paths);
    QPixmap makeThumb(const QString& path);

    QPointer<CanvasWidget> m_canvas;
    std::function<QPointF(int)> m_dropPoint;
    int m_dropped = 0; // puestos desde que se abrió
    bool m_placing = false;
    DropdownRequestFn m_dropdownOpener;

    QString m_folder;
    Mode m_mode = Mode::Use;
    QStringList m_picked; // lo marcado o lo que se está moviendo
    bool m_naming = false;
    QString m_renaming; // vacío: la carpeta es nueva
    int m_hover = 0;    // Action

    EditorIconButton* m_close = nullptr;
    EditorSearchField* m_search = nullptr;
    EditorSearchField* m_name = nullptr;
    ElementsView* m_view = nullptr;
    std::unique_ptr<ElementsThumbs> m_thumbs;
    QWidget* m_menuAnchor = nullptr;
};

} // namespace finily
