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

// Exportar: qué se va a guardar (a la izquierda) y cómo (a la derecha). PDF, imágenes o cuaderno Finily.
class EditorExportSheet : public EditorSheet {
    Q_OBJECT

public:
    enum Format { Pdf = 0, Image = 1, Finily = 2 };
    enum Range { All = 0, Current = 1, Marked = 2 };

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

signals:
    void message(const QString& text);

protected:
    void layoutBody(const QRect& body) override;
    void hideEvent(QHideEvent* event) override;

private:
    void rebuild();
    void askWhere();
    bool hasMarkedPages() const;
    QVector<int> chosenPages() const;
    QVector<PageData> pagesData() const; // con las opciones ya aplicadas
    QString baseName() const;

    QPointer<CanvasWidget> m_canvas;
    ExportStack* m_stack = nullptr;
    EditorForm* m_form = nullptr;
    Format m_format = Pdf;
    Range m_range = All;
    bool m_grid = true;
    bool m_notes = true;
    bool m_busy = false;
    QStringList m_openPaths;
    QThreadPool m_pool;
};

} // namespace finily
