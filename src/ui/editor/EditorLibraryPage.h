#pragma once

#include "engine/FormulaCatalog.h"
#include "ui/editor/EditorTheme.h"
#include "ui/editor/MediaPacks.h"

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

// Cursos y paquetes de la Tienda: «for:algebra», «sti:Miku», «sel:Examen».
bool libraryPackOn(const QString& id);
void setLibraryPackOn(const QString& id, bool on);

QFont courseBadgeFont();

// La pestaña Fórmulas de Elementos, y lo que encuentra el buscador en todo.
class EditorLibraryPage : public QWidget {
    Q_OBJECT

public:
    explicit EditorLibraryPage(CanvasWidget* canvas, QWidget* ghostHost, QWidget* parent = nullptr);
    ~EditorLibraryPage() override;

    void setQuery(const QString& text); // vacío: lo de su pestaña
    void prepareToOpen();
    void refresh();
    void showCourse(const QString& courseId, bool animate = true);
    void showCoursesRoot(bool animate = true);
    QString activeCourseId() const { return m_courseId; }
    bool insertFormulaById(const QString& id, const QPointF* screenDrop = nullptr);
    void setOwnImages(std::function<QVector<MediaPack>(const QString& query)> fn) { m_ownImages = std::move(fn); }
    void setDropPoint(std::function<QPointF(int nth)> fn) { m_dropPoint = std::move(fn); }
    void applyEditorTheme(bool dark);

signals:
    void writeRequested();                       // «Escribir una fórmula»
    void photoTapped(const QString& path);       // una imagen o un sticker suyo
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
    std::function<QVector<MediaPack>(const QString&)> m_ownImages;
    QString m_query;
    QString m_courseId; // vacío = lista de cursos
    EditorPalette m_pal = editorPaletteFor(false);
    bool m_dark = false;

    FormulasScrollView* m_view = nullptr;
    std::unique_ptr<FormulasCache> m_cache;
    QPointer<FormulaDragGhost> m_ghost;
};

} // namespace finily
