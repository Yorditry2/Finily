#pragma once

#include "ui/home/HomeTheme.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QHBoxLayout;
class QLineEdit;

namespace finily {

class HeaderIconButton;
class HeaderPillButton;
class HeaderTitle;
class SearchScopeChip;
class SegControl;

// Parte de arriba de la biblioteca, que se desplaza con la rejilla: título grande,
// buscador siempre a la vista y, en Documentos, tipo y orden.
class LibraryTop : public QWidget {
    Q_OBJECT

public:
    explicit LibraryTop(QWidget* parent = nullptr);
    QRect searchRect() const;

    void setTitle(const QString& title, const QColor& dot = {}); // `dot`: color de la etiqueta
    void setFiltersVisible(bool visible);
    void setSortVisible(bool visible); // la Tienda no se ordena
    void setSearchVisible(bool visible);
    void setFilter(int kind, const QString& sortLabel); // kind -1: ninguno de los cuatro
    void setScope(const QString& name);
    void applyTheme(const HomePalette& pal, bool dark);
    QLineEdit* edit() const { return m_edit; }
    SearchScopeChip* scope() const { return m_scope; }
    int contentHeight() const; // alto que necesita con lo que está a la vista

signals:
    void kindPicked(int kind);
    void sortRequested(const QPoint& globalPos);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QRect clearRect() const;
    void relayout();

    QString m_title;
    QColor m_dot;
    bool m_filters = true, m_searchOn = true;
    bool m_dark = false;
    QLineEdit* m_edit = nullptr;
    SearchScopeChip* m_scope = nullptr;
    SegControl* m_kinds = nullptr;
    HeaderPillButton* m_sort = nullptr;
};

// Barra fija: volver o migas, título pequeño al desplazar y los botones
// [Vaciar] [filtro] [Seleccionar] [+ Nuevo], o [Todas] [Listo] al elegir varias.
class HomeHeader : public QWidget {
    Q_OBJECT

public:
    explicit HomeHeader(QWidget* parent = nullptr);

    LibraryTop* top() const { return m_top; }

    void setSectionTitle(const QString& title);
    void setFolderBreadcrumb(const QString& relativePath);
    void setTagTitle(const QString& tagName, const QColor& color);
    // Qué botones tocan en esta vista.
    void setActions(bool trash, bool tag, bool hasItems, bool selecting);
    void setScroll(int y); // el título pequeño aparece cuando el grande se va

    QString searchText() const;
    QRect newButtonGeometry() const; // en coordenadas de la cabecera
    QRect filterButtonGeometry() const;
    void setFilterActive(bool active);
    // Ficha de ámbito dentro del buscador («Apuntes ×»); vacío = toda la biblioteca.
    void setSearchScope(const QString& name);
    void openSearch();
    void closeSearch();

    void applyTheme(const HomePalette& pal, bool dark);

signals:
    void searchTextChanged(const QString& text);
    void breadcrumbClicked(const QString& relativePath);
    void newRequested();
    void filterRequested();
    void searchScopeCleared();
    void searchSubmitted();
    void emptyTrashRequested();
    void editTagRequested();
    void selectRequested();
    void selectAllRequested();
    void selectDoneRequested();

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuildCrumbs(const QStringList& ancestors); // vacío: sin migas

    HomePalette m_pal = homePaletteFor(false);
    bool m_dark = false;
    QString m_crumbKey;

    LibraryTop* m_top = nullptr;
    QWidget* m_crumbBox = nullptr;
    QHBoxLayout* m_crumbRow = nullptr;
    HeaderTitle* m_smallTitle = nullptr;
    HeaderPillButton* m_emptyTrashBtn = nullptr;
    HeaderIconButton* m_filterBtn = nullptr;
    HeaderPillButton* m_editTagBtn = nullptr;
    HeaderPillButton* m_selectBtn = nullptr;
    HeaderPillButton* m_newBtn = nullptr;
    HeaderPillButton* m_allBtn = nullptr;
    HeaderPillButton* m_doneBtn = nullptr;
};

} // namespace finily
