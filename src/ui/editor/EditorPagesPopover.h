#pragma once

#include "ui/editor/EditorPageOps.h"
#include "ui/editor/EditorPageThumbs.h"
#include "ui/editor/EditorSheet.h"
#include "ui/editor/EditorTheme.h"

#include <functional>

namespace finily {

// Páginas e índice de un documento, colgados de «3 de 11». Las miniaturas se vacían al cerrarse.
class EditorPagesPopover : public EditorGlassCard {
    Q_OBJECT

public:
    struct Source {
        std::function<const PageData*(int)> page;
        PageLook look;
        int count = 1;
        int current = 0;
        PageTopics topics;
        bool canExpand = false; // se puede ver en grande
        bool canAdd = false;    // se le pueden agregar hojas
        bool canChangeDocument = false; // lado de referencia: puede enseñar otro
    };

    explicit EditorPagesPopover(QWidget* parent = nullptr);

    // `keep`: el documento cambió con el panel abierto; no se mueve de donde estabas.
    void load(Source source, int maxHeight, bool keep = false);
    void choosePages(int first); // elegir varias para eliminarlas
    void editTag(int page);      // poner o editar etiqueta / tema de una página
    void applyEditorTheme(bool dark) override;

signals:
    void picked(int page);
    void addRequested(int count); // hojas en blanco después de la actual
    void deleteRequested(const QVector<int>& pages); // en orden
    void moveRequested(int fromPage, int insertBefore);
    void markToggled(int page);
    void renameRequested(int page, const QString& title);
    void menuRequested(int page, const QPoint& globalPos);
    void expandRequested();
    void otherDocumentRequested();

protected:
    void hideEvent(QHideEvent* event) override;

private:
    class List;
    void jump();
    enum class Foot { Go, Add, Delete, Tag }; // la fila de abajo: ir a una página, agregar, eliminar o etiquetar
    void showFoot(Foot foot);
    void showChosen();
    void showCount();
    void stepCount(int by);

    List* m_list = nullptr;
    EditorSegControl* m_seg = nullptr;
    EditorIconButton* m_expandBtn = nullptr;
    EditorSearchField* m_edit = nullptr;
    EditorIconButton* m_trash = nullptr;
    EditorIconButton* m_add = nullptr;
    // Agregar: ×, − 3 + y el botón
    EditorIconButton* m_back = nullptr;
    EditorLineEdit* m_number = nullptr;
    EditorIconButton* m_less = nullptr;
    EditorIconButton* m_more = nullptr;
    EditorPillButton* m_addBtn = nullptr;
    // Etiquetar
    EditorLineEdit* m_tagEdit = nullptr;
    EditorPillButton* m_tagSave = nullptr;
    int m_taggingPage = -1;
    // Eliminar
    EditorPillButton* m_cancel = nullptr;
    EditorPillButton* m_delete = nullptr;
    void loadStrip(Source source, int height, bool keep);
    const bool m_strip; // tableta
    int m_count = 1;
    bool m_canExpand = false;
    bool m_canAdd = false;
};

} // namespace finily
