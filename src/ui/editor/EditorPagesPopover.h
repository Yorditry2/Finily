#pragma once

#include "ui/editor/EditorPageOps.h"
#include "ui/editor/EditorPageThumbs.h"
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

    void load(Source source, int maxHeight);
    void applyEditorTheme(bool dark) override;

signals:
    void picked(int page);
    void addRequested(int count); // hojas en blanco después de la actual
    void expandRequested();
    void otherDocumentRequested();

protected:
    void hideEvent(QHideEvent* event) override;

private:
    class List;
    void jump();
    void offerCounts(bool on); // «Varias» cambia la fila por cuántas

    List* m_list = nullptr;
    EditorSegControl* m_seg = nullptr;
    EditorSearchField* m_edit = nullptr;
    EditorChipButton* m_addOne = nullptr;
    EditorChipButton* m_addMany = nullptr;
    QVector<EditorChipButton*> m_counts;
    EditorIconButton* m_expandBtn = nullptr;
    int m_count = 1;
    bool m_canExpand = false;
    bool m_canAdd = false;
};

} // namespace finily
