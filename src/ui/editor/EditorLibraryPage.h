#pragma once

#include "engine/FormulaCatalog.h"
#include "ui/editor/EditorTheme.h"

#include <QPixmap>
#include <QPointer>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>

namespace finily {

class CanvasWidget;
class FormulaDragGhost;
class FormulasCache;
class FormulasScrollView;

// Cursos y paquetes de la Tienda: «for:algebra», «sti:Miku», «sel:Examen», «img:Biología».
bool libraryPackOn(const QString& id);
void setLibraryPackOn(const QString& id, bool on);

QFont courseBadgeFont();

// Las pestañas Fórmulas e Imágenes de Elementos, y lo que encuentra el buscador en todo.
class EditorLibraryPage : public QWidget {
    Q_OBJECT

public:
    enum Mode { Formulas, Images };

    explicit EditorLibraryPage(CanvasWidget* canvas, QWidget* ghostHost, QWidget* parent = nullptr);
    ~EditorLibraryPage() override;

    void setMode(Mode mode);
    void setQuery(const QString& text); // vacío: lo de su pestaña
    void prepareToOpen();
    void refresh();
    void showCourse(const QString& courseId, bool animate = true);
    void showCoursesRoot(bool animate = true);
    QString activeCourseId() const { return m_courseId; }
    bool insertFormulaById(const QString& id, const QPointF* screenDrop = nullptr);
    void setDropPoint(std::function<QPointF(int nth)> fn) { m_dropPoint = std::move(fn); }
    void applyEditorTheme(bool dark);

signals:
    void writeRequested();                       // «Escribir una fórmula»
    void imageRequested();                       // «Traer de la computadora»
    void photoTapped(const QString& path);       // una imagen ya usada
    void sealTapped(const QString& text, const QColor& color);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void rebuildContent(int slideDir = 0);
    void recordRecent(const QString& id);
    QPixmap renderCardPreview(const FormulaEntry& entry, const QSize& logicalSize) const;
    void handleDragEnd(const FormulaEntry& entry, const QPoint& globalPos);

    QPointer<CanvasWidget> m_canvas;
    std::function<QPointF(int)> m_dropPoint;
    int m_dropped = 0; // puestos desde que se abrió
    Mode m_mode = Formulas;
    QString m_query;
    QString m_courseId; // vacío = lista de cursos
    EditorPalette m_pal = editorPaletteFor(false);
    bool m_dark = false;

    FormulasScrollView* m_view = nullptr;
    std::unique_ptr<FormulasCache> m_cache;
    QPointer<FormulaDragGhost> m_ghost;
};

} // namespace finily
