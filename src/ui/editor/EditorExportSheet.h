#pragma once

#include "ui/editor/EditorPageThumbs.h"
#include "ui/editor/EditorSheet.h"

#include <QPointer>
#include <QStringList>
#include <QThreadPool>
#include <QVector>

namespace finily {

class CanvasWidget;
class ExportStack;
class ExportPicker;

// Exportar: qué se va a guardar (a la izquierda) y cómo (a la derecha). PDF, imágenes o cuaderno Finily.
class EditorExportSheet : public EditorSheet {
    Q_OBJECT

public:
    enum Format { Pdf = 0, Image = 1, Finily = 2 };
    // Con huecos: sin lo que se guardó para mostrar después (los pasos de la clase).
    enum Practice { Complete = 0, Blanks = 1, Both = 2 };
    enum Range { All = 0, Current = 1, Marked = 2, Custom = 3 };

    explicit EditorExportSheet(CanvasWidget* canvas, QWidget* parent = nullptr);
    ~EditorExportSheet() override;

    void openExport(Format format = Pdf);
    void setOpenPaths(const QStringList& paths) { m_openPaths = paths; } // cuadernos abiertos: no se pisan
    void applyEditorTheme(bool dark) override;
    void choose(Format format, Range range, bool grid, bool notes);
    // Escribe ya, sin preguntar dónde. `path` es un archivo, o una carpeta si salen varias imágenes.
    bool exportTo(const QString& path);
    bool busy() const { return m_busy; }
    int pagesToExport() const { return int(chosenPages().size()); }
    // «1-5, 8» ↔ páginas desde 0, en orden y sin repetir. Lo que no se entiende o no existe se salta.
    static QVector<int> pagesFromText(const QString& text, int count);
    static QString textFromPages(const QVector<int>& pages);

signals:
    void message(const QString& text);

protected:
    void layoutBody(const QRect& body) override;
    void hideEvent(QHideEvent* event) override;

private:
    void rebuild();
    void onPicked(const QString& id, int index);
    void onEdited(const QString& id, const QString& text);
    QVector<Range> ranges() const; // las que ofrece este documento
    void askWhere();
    bool hasMarkedPages() const;
    QVector<int> chosenPages() const;
    QVector<PageData> pagesData(bool blanks) const; // con las opciones ya aplicadas
    bool hasSteps(const QVector<int>& pages) const;
    Practice practice() const; // la elegida, si se ofrece aquí
    QString baseName() const;
    QString extension() const;
    bool manyFiles() const; // salen varios: se pide una carpeta

    QPointer<CanvasWidget> m_canvas;
    ExportStack* m_stack = nullptr;
    ExportPicker* m_picker = nullptr;
    EditorForm* m_form = nullptr;
    Format m_format = Pdf;
    Range m_range = All;
    bool m_grid = true;
    bool m_notes = true;
    QString m_name;        // el que se escribió; vacío, el del cuaderno
    QVector<int> m_picked; // las de «Elegir»
    QString m_pickedText;
    Practice m_practice = Complete;
    bool m_split = false;  // un PDF por página
    bool m_wide = true;    // cabe la parte de las miniaturas
    bool m_jpg = false;
    int m_quality = 1;     // 0 ligera, 1 buena, 2 máxima
    bool m_busy = false;
    QStringList m_openPaths;
    QThreadPool m_pool;
};

} // namespace finily
