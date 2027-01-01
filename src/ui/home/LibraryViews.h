#pragma once

#include "engine/LibraryStore.h"
#include "ui/home/HomeTheme.h"

#include <QImage>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <functional>

class QLabel;
class QHBoxLayout;
class QPropertyAnimation;
class QVariantAnimation;

namespace finily {

// Filtro y orden de la biblioteca (mockup 09, escena 02). El orden se recuerda
// entre sesiones; tipo, fecha y etiquetas se reinician al cerrar (DESIGN.md).
struct LibraryFilter {
    enum Kind { AllKinds = 0, Boards, Notebooks, Pdfs, Folders };
    enum Date { AnyDate = 0, Today, LastWeek, ThisMonth, ThisYear, Older };
    enum Size { AnySize = 0, Light, Medium, Heavy }; // hasta 1 MB, hasta 10 MB o más
    enum Pages { AnyPages = 0, OnePage, Few, Many };  // una, hasta 20 o más
    enum Sort { Recent = 0, Name = 1, Created = 2, Largest = 3 };

    int kind = AllKinds;
    int date = AnyDate;
    int size = AnySize;
    int pages = AnyPages;
    int sort = Recent;
    QStringList tagIds;

    int activeCount() const {
        return int(kind != AllKinds) + int(date != AnyDate) + int(size != AnySize) + int(pages != AnyPages) + int(sort != Recent) + int(tagIds.size());
    }
    bool acceptsFolders() const {
        return (kind == AllKinds || kind == Folders) && date == AnyDate && size == AnySize && pages == AnyPages && tagIds.isEmpty();
    }
    bool acceptsDocument(const NotebookMeta& meta) const;
    static QString kindLabel(int kind);
    static QString kindIcon(int kind);
    static QString dateLabel(int date);
    static QString sizeLabel(int size);
    static QString pagesLabel(int pages);
    static QString sortLabel(int sort);
    static int loadSavedSort();
    static void saveSort(int sort);
};

void sortDocuments(QVector<NotebookMeta>& docs, int sort);

// Estado vacío del mockup 08: dibujo de línea fina, frase y una sola salida.
class EmptyStateView : public QWidget {
    Q_OBJECT

public:
    struct Action {
        QString label;
        std::function<void()> run;
        QString icon = {};
        bool danger = false;
    };

    explicit EmptyStateView(QWidget* parent = nullptr);
    void applyTheme(const HomePalette& pal, bool dark);
    // `art`: nombre del dibujo en resources/icons/empty; `body` admite <b>…</b> y <kbd>…</kbd>.
    void setContent(const QString& art, const QString& title, const QString& body,
                    const QVector<Action>& actions = {});
    int preferredHeight() const;

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void relayout();
    QString bodyHtml() const;

    HomePalette m_pal = homePaletteFor(false);
    bool m_dark = false;
    QString m_art;
    QSize m_artSize;
    QString m_body;
    QLabel* m_title = nullptr;
    QLabel* m_bodyLabel = nullptr;
    QWidget* m_actionsBox = nullptr;
    QHBoxLayout* m_actionsRow = nullptr;
};

// Flecha punteada suave que apunta a «+ Nuevo» en la primera vez.
class FirstRunHint : public QWidget {
public:
    explicit FirstRunHint(QWidget* parent = nullptr);
    void applyTheme(const HomePalette& pal) { m_pal = pal; update(); }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    HomePalette m_pal = homePaletteFor(false);
};

// Rótulo de grupo de resultados: «CARPETAS 1».
class ResultGroupLabel : public QWidget {
public:
    ResultGroupLabel(const QString& title, QWidget* parent = nullptr);
    void applyTheme(const HomePalette& pal) { m_pal = pal; update(); }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QString m_title;
    HomePalette m_pal = homePaletteFor(false);
};

// Fichas de lo aplicado bajo la cabecera, cada una con su ×.
class FilterChipsBar : public QWidget {
    Q_OBJECT

public:
    explicit FilterChipsBar(QWidget* parent = nullptr);
    void applyTheme(const HomePalette& pal, bool dark);
    void setTags(const QVector<TagInfo>& tags);
    // En Documentos no repite el tipo ni el orden: ya se ven arriba.
    void setFilter(const LibraryFilter& filter, bool documentsView);
    bool hasChips() const { return !m_chips.isEmpty(); }

signals:
    void filterChanged(const finily::LibraryFilter& filter);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    struct Chip {
        QString icon;
        QString label;
        int field = 0; // 0 tipo, 1 fecha, 2 orden, 3 etiqueta, 5 tamaño, 6 páginas
        QString tagId;
        QRectF rect;
    };
    void rebuild();

    LibraryFilter m_filter;
    QVector<TagInfo> m_tags;
    QVector<Chip> m_chips;
    bool m_docsView = false;
    int m_hover = -1;
    HomePalette m_pal = homePaletteFor(false);
    bool m_dark = false;
};

// «Todo · Pizarras · Cuadernos · PDF», al empezar Documentos. Mismo orden que LibraryFilter::Kind.
class KindTabs : public QWidget {
    Q_OBJECT

public:
    explicit KindTabs(QWidget* parent = nullptr);
    void setCurrent(int kind);
    void setDark(bool dark);

signals:
    void picked(int kind);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QRectF tab(int i) const;
    int tabAt(const QPointF& pos) const;

    int m_current = 0;
    int m_hover = -1;
    bool m_dark = false;
};

// Barra de abajo al elegir varias: cuántas hay y qué hacer con ellas.
class SelectionBar : public QWidget {
    Q_OBJECT

public:
    enum Action { Move, Tag, Favorite, Trash, Restore, Erase };

    explicit SelectionBar(QWidget* parent = nullptr);
    void setDark(bool dark);
    void showFor(int count, bool trash, const QRect& area); // `area`: zona de la biblioteca en el padre
    QPoint anchorFor(Action action) const;                  // esquina del botón, en el padre

signals:
    void picked(finily::SelectionBar::Action action);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    struct Item {
        Action action;
        QString icon, label;
        QRect rect;
    };
    QRect pill() const { return rect().adjusted(18, 40, -18, -20); }

    QVector<Item> m_items;
    int m_count = 0;
    int m_hover = -1;
    bool m_dark = false;
};

// Panel de filtros, hijo directo de HomeScreen; se abre desde «Más filtros», en el menú de ordenar.
// En Documentos el tipo ya está a la vista: ahí solo se ofrece «Carpetas».
class FilterPanel : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal progress READ progress WRITE setProgress)

public:
    explicit FilterPanel(QWidget* parent = nullptr);
    void applyTheme(const HomePalette& pal, bool dark);
    void setTags(const QVector<TagInfo>& tags);
    // `anchor`: rectángulo del botón de filtro en coordenadas del padre.
    void popup(const QRect& anchor, const LibraryFilter& filter, bool documentsView);
    void closePanel();
    qreal progress() const { return m_progress; }
    void setProgress(qreal p);

signals:
    void filterChanged(const finily::LibraryFilter& filter);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    struct Hit {
        QRectF rect;
        int field = 0; // 0 tipo, 1 fecha, 3 restablecer, 4 etiqueta, 5 tamaño, 6 páginas
        int value = 0;
        QString tagId;
    };
    void layoutPanel();

    LibraryFilter m_filter;
    QVector<TagInfo> m_tags;
    bool m_docsView = false;
    bool m_closing = false;
    QRect m_anchor;
    QRectF m_panel;
    QVector<Hit> m_hits;
    int m_hover = -1;
    qreal m_progress = 1.0;
    QPropertyAnimation* m_anim = nullptr;
    HomePalette m_pal = homePaletteFor(false);
    bool m_dark = false;
};

} // namespace finily
