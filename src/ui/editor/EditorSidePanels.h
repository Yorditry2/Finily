#pragma once

#include "engine/StickerLibrary.h"
#include "ui/editor/EditorTheme.h"
#include "ui/editor/MediaPacks.h"

#include <QHash>
#include <QImage>
#include <QPair>
#include <QPixmap>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>

namespace finily {

class CanvasWidget;

class EditorLibraryPage;
class ElementsStrip;
class ElementsView;
class ElementsThumbs;
struct ElementItem;

// Elementos: Fórmulas | Stickers | Sellos | Imágenes, un buscador para todo y la Tienda, donde se agrega o quita
// cada curso o paquete. Aguanta cientos: solo se pinta lo visible y las miniaturas se crean al verse.
class EditorElementsPanel : public EditorGlassCard {
    Q_OBJECT

public:
    enum Tab { Formulas, Stickers, Seals, Images };

    explicit EditorElementsPanel(CanvasWidget* canvas, QWidget* parent = nullptr);
    ~EditorElementsPanel() override;

    void setDropdownOpener(DropdownRequestFn fn);
    void openTab(int tab = -1); // -1: la última. Relee paquetes y recientes y vacía el buscador
    int tab() const { return m_tab; }
    bool goBack();              // un paso atrás; false si ya no queda más que cerrar
    void search(const QString& text); // como escribir en el buscador
    void focusSearch();
    void syncFromCanvas();
    void showPack(PackKind kind, const QString& name); // recién creado o cambiado
    void applyEditorTheme(bool dark) override;
    // Dónde poner lo que se inserta (en el lienzo), para que el panel no lo tape. `nth` cuenta los ya puestos.
    void setDropPoint(std::function<QPointF(int nth)> fn);
    bool isPlacing() const { return m_placing; }

signals:
    void closeRequested();
    void writeRequested();
    void imageRequested();
    void packRequested(PackKind kind, const MediaPack& pack); // crear (sin nombre) o editar

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    static constexpr int kTabCount = 4, kCloseHit = kTabCount, kStoreHit = kTabCount + 1;

    void loadPacks();
    void toggleFavoriteSticker(const QString& path);
    void addToPack(PackKind kind, const QString& name);
    QVector<MediaPack> findImages(const QString& query) const;
    void setStore(bool on);
    void rebuild();
    void rebuildStickers(QVector<ElementItem>& items, qreal& y);
    void rebuildImages(QVector<ElementItem>& items, qreal& y);
    void rebuildSeals(QVector<ElementItem>& items, qreal& y);
    void rebuildStore(QVector<ElementItem>& items, qreal& y);
    void rebuildStrips();
    void relayout();
    QRectF hitRect(int hit) const; // pestañas, cerrar y Tienda
    int hitAt(const QPointF& pos) const;
    void jumpTo(const QString& section);
    void syncDockWithScroll(qreal offset);
    void createSeal();
    bool place(const std::function<bool()>& insert);
    void useItem(const ElementItem& item);
    void useSticker(const QString& path);
    void openItemMenu(const ElementItem& item, const QRect& rectInPanel);
    QString sealThumbKey(const QString& text, const QColor& color) const;
    QPixmap makeThumb(const QString& key);
    bool isAnimated(const QString& path);

    QPointer<CanvasWidget> m_canvas;
    std::function<QPointF(int)> m_dropPoint;
    int m_dropped = 0; // puestos desde que se abrió
    bool m_placing = false;
    DropdownRequestFn m_dropdownOpener;
    Tab m_tab = Formulas;
    bool m_store = false;
    int m_hover = -1;

    QVector<MediaPack> m_stickers;
    QVector<MediaPack> m_images;
    QStringList m_loose; // imágenes sueltas que trajo hace poco
    QStringList m_favorites;
    QStringList m_recents;
    QHash<QString, bool> m_animated; // ruta -> se mueve
    bool m_onlyGif = false;
    QVector<QPair<QString, qreal>> m_sections; // apartado -> altura en la lista
    qreal m_jumpTarget = -1.0;

    EditorSearchField* m_search = nullptr;
    EditorLibraryPage* m_library = nullptr; // Fórmulas y lo encontrado
    ElementsView* m_view = nullptr;         // Stickers, Sellos, Imágenes y Tienda
    ElementsStrip* m_dock = nullptr;        // paquetes de stickers
    EditorSearchField* m_newSeal = nullptr;
    EditorIconButton* m_newSealBtn = nullptr;
    std::unique_ptr<ElementsThumbs> m_thumbs;
    QWidget* m_menuAnchor = nullptr;
};

} // namespace finily
