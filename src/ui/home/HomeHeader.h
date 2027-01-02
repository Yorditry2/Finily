#pragma once

#include "ui/home/HomeTheme.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QHBoxLayout;
class QLineEdit;

namespace finily {

class HeaderPillButton;
class HeaderTitle;
class SearchScopeChip;

// Parte de arriba de la biblioteca, que se desplaza con la rejilla: título grande,
// buscador siempre a la vista y, en Documentos, tipo y orden.
class LibraryTop : public QWidget {
    Q_OBJECT

public:
    explicit LibraryTop(QWidget* parent = nullptr);
    QRect searchRect() const;

    void setTitle(const QString& title, const QColor& dot = {}); // `dot`: color de la etiqueta
    void setSortVisible(bool visible);
    QRect sortButton() const; // la Tienda no se ordena
    void setSortLabel(const QString& sortLabel);
    void setScope(const QString& name);
    void applyTheme(const HomePalette& pal, bool dark);
    QLineEdit* edit() const { return m_edit; }
    SearchScopeChip* scope() const { return m_scope; }
    int contentHeight() const; // alto que necesita con lo que está a la vista

signals:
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
    bool m_dark = false;
    QLineEdit* m_edit = nullptr;
    SearchScopeChip* m_scope = nullptr;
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
    void setStorePack(const QString& name); // «‹ Tienda  Geometría»
    enum class StoreAction { None, Download, Busy, Done };
    // El botón de la página de un paquete, en lugar del buscador y «Nuevo». `progress`: de 0 a 1.
    void setStoreAction(StoreAction action, const QString& text = {}, qreal progress = 0.0);
    void setTagTitle(const QString& tagName, const QColor& color);
    // Qué botones tocan en esta vista.
    void setActions(bool trash, bool tag, bool hasItems, bool selecting);
    void setScroll(int y); // el título pequeño aparece cuando el grande se va

    QString searchText() const;
    QWidget* newButton() const;
    // Ficha de ámbito dentro del buscador («Apuntes ×»); vacío = toda la biblioteca.
    void setSearchScope(const QString& name);
    void openSearch();
    void closeSearch();

    void applyTheme(const HomePalette& pal, bool dark);

signals:
    void searchTextChanged(const QString& text);
    void breadcrumbClicked(const QString& relativePath);
    void newRequested();
    void storeDownloadRequested();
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
    HeaderPillButton* m_editTagBtn = nullptr;
    HeaderPillButton* m_selectBtn = nullptr;
    HeaderPillButton* m_newBtn = nullptr;
    HeaderPillButton* m_storeBtn = nullptr;
    bool m_inPack = false;
    HeaderPillButton* m_allBtn = nullptr;
    HeaderPillButton* m_doneBtn = nullptr;
};

} // namespace finily
