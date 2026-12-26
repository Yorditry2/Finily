#pragma once

#include "core/Types.h"
#include "ui/editor/EditorPageThumbs.h"
#include "ui/editor/EditorTheme.h"

#include <QColor>
#include <QEvent>
#include <QImage>
#include <QPointF>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVector>
#include <QWidget>

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

class QVariantAnimation;

namespace finily {

class CanvasWidget;

// Separador entre los dos lados: se arrastra, y con doble clic vuelve a la mitad.
class SplitDividerHandle : public QWidget {
    Q_OBJECT

public:
    static constexpr int kLine = 2, kGrab = 16, kWidth = 40; // raya, franja que se agarra y botón redondo

    explicit SplitDividerHandle(QWidget* parent = nullptr);

    void applyEditorTheme(bool dark);

signals:
    void draggedToParentX(int parentX);
    void released();
    void resetRatioRequested();
    void swapRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void endDrag();
    QRectF swapRect() const;
    bool m_overSwap = false;

    EditorPalette m_pal;
    bool m_hovered = false;
    bool m_dragging = false;
    qreal m_grabX = 0.0; // dónde se agarró, para que no salte al empezar
};

// Cápsula de cada lado: documento, página y cerrar. Con el botón derecho, cambiar de lado y moverlos juntos.
class SplitSideHeader : public QWidget {
    Q_OBJECT

public:
    static constexpr int kHeight = 48;
    int fitWidth(int maxWidth) const; // lo que ocupa con su nombre completo

    explicit SplitSideHeader(QWidget* parent = nullptr);

    void applyEditorTheme(bool dark);
    void setInfo(const QString& title, int page, int count, bool writing, bool board);
    QString title() const { return m_title; }

signals:
    // Zonas en coordenadas del contenedor, para colgar de ellas el menú o las miniaturas.
    void documentRequested(const QRect& anchorInParent);
    void pagesRequested(const QRect& anchorInParent);
    void mapRequested(const QRect& anchorInParent);
    void moreRequested(const QRect& anchorInParent);
    void closeRequested();
    void stepRequested(int delta);

protected:
    void contextMenuEvent(QContextMenuEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    enum Zone { Doc, Prev, Pages, Next, Map, Close, ZoneCount };
    qreal pagesWidth() const;
    QRectF zoneRect(int zone) const;
    int zoneAt(const QPointF& pos) const;
    QString pagesText() const;

    EditorPalette m_pal;
    QString m_title;
    int m_page = 0;
    int m_count = 1;
    bool m_writing = false;
    bool m_board = false; // pizarra: se puede elegir qué parte se ve
    int m_hover = -1;
    int m_pressed = -1;
};

// Plano de una pizarra: el recuadro es lo que se ve en ese lado y se lleva con el dedo o el lápiz.
class SplitMapPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit SplitMapPopover(QWidget* parent = nullptr);

    void load(const PageData& page, const PageLook& look, const Viewport& view, const QSize& side, int maxHeight);

signals:
    void moved(const Viewport& view);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    QRectF mapRect() const { return QRectF(rect()).adjusted(8.0, 8.0, -8.0, -8.0); }
    double scale() const { return mapRect().width() / m_world.width(); }
    void centerOn(const QPointF& pos);

    PageThumbs m_thumbs;
    QByteArray m_key;
    QRectF m_world; // lo dibujado, con algo de aire
    Viewport m_view;
    QSizeF m_side;
};

// Lo que se pinta por encima de los dos lados mientras se arrastra: destino iluminado, pestaña que
// viaja, lado que se va a cerrar y recorte que vuela. No recibe toques.
class SplitOverlay : public QWidget {
    Q_OBJECT

public:
    explicit SplitOverlay(QWidget* parent = nullptr);

    void applyEditorTheme(bool dark);
    void showTab(const QString& title, const QPointF& at, const QRectF& target); // target vacío: no hay destino
    void showClosing(const QRectF& side);
    void fly(const QImage& crop, const QRectF& from, const QRectF& to, std::function<void()> done);
    void clear();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QRectF tabRect() const;

    EditorPalette m_pal;
    QString m_tab;
    QPointF m_tabAt;
    QRectF m_target;
    QRectF m_closing;
    QImage m_crop;
    QRectF m_from;
    QRectF m_to;
    qreal m_t = 0.0;
    QVariantAnimation* m_anim = nullptr;
};

// Lado de referencia de la vista dividida, ligero: muestra otra página del mismo documento u otra
// pestaña sin duplicar el lienzo. Al apoyar el lápiz o el ratón pide que el CanvasWidget se traslade
// aquí y le pasa ese mismo trazo desde el primer punto.
class SplitReferencePane : public QWidget {
    Q_OBJECT

public:
    enum class SourceKind {
        SameDocument,
        OtherDocument
    };

    struct ExternalDocStyle {
        ThemeId theme = ThemeId::PaperLight;
        QColor customBackground;
        BackgroundTemplate background = BackgroundTemplate::Dots;
        double templateScale = 1.0;
        PageFormat pageFormat = PageFormat::Infinite;
    };

    explicit SplitReferencePane(CanvasWidget* canvas, QWidget* parent = nullptr);
    ~SplitReferencePane() override;

    // Traslada el lienzo a este lado; false si ahora no se puede.
    void setActivateHandler(std::function<bool()> handler) { m_activate = std::move(handler); }

    SourceKind sourceKind() const { return m_source; }
    int pageIndex() const { return m_pageIndex; }
    int pageCount() const;
    const PageData* pageAt(int index) const;
    PageLook look() const;
    QColor deskColor() const;
    bool isDeskDark() const;
    Viewport currentViewport() const { return m_vp; }
    void setViewport(const Viewport& vp);

    void showSameDocumentPage(int index);
    void setExternalPages(QVector<PageData> pages, int initialPage, const ExternalDocStyle& style);
    void syncFromCanvas();
    void goToPage(int index);
    void moveBy(double dy);
    void fitPageToView();

signals:
    void pressed();              // se tocó este lado: hay que cerrar lo que esté abierto encima
    void movedByUser(double dy); // desplazamiento vertical en píxeles
    void pageChanged(int delta);
    void noteTapped(int page, const QString& anchorId); // número de apunte: el lienzo va a su pareja

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;

private:
    const PageData* activePage() const;
    QRectF activeSheetRect(const PageData& page) const;
    QPointF screenToWorld(const QPointF& screen) const;
    Viewport fittedViewport(const QSize& size) const;
    void clampView();
    void invalidateCache();
    void rebuildCache(const QVector<QRectF>& strips = {});
    void panCacheTo(const Viewport& target);
    bool pdfTilesExact();
    // Zoom con rueda en curso o esperando el render exacto: se muestra la caché reescalada.
    bool zoomSettling() const { return m_zoomSettle->isActive() || m_sharpPending; }
    void cancelActivePointer();
    void beginPan(const QPointF& screenPos);
    void movePan(const QPointF& screenPos);
    void endPan(const QPointF& screenPos);
    bool tryActivateLinkAt(const QPointF& world);
    bool overNoteBadge(const QPointF& world) const;

    // Paso del trazo al lienzo
    bool writesHere(const QPointF& pos, Qt::KeyboardModifiers mods) const;
    void sendTablet(const QTabletEvent& event, QEvent::Type type) const;
    void sendMouse(const QMouseEvent& event) const;
    void startWriting();

    QPointer<CanvasWidget> m_canvas;
    std::function<bool()> m_activate;
    SourceKind m_source = SourceKind::SameDocument;
    int m_pageIndex = 0;
    QVector<PageData> m_externalPages;
    ExternalDocStyle m_externalStyle;
    Viewport m_vp;
    int m_lastSyncedPageCount = -1;

    // Caché estática del panel de comparación (se libera al cerrar)
    QImage m_cache;
    Viewport m_cacheVp;
    bool m_cacheDirty = true;
    QTimer* m_zoomSettle = nullptr;
    bool m_sharpPending = false; // zoom asentado, esperando el render exacto del PDF

    bool m_panning = false;
    bool m_tabletDown = false;
    bool m_forwarding = false; // el lienzo ya está aquí: este gesto es suyo hasta soltar
    std::vector<std::unique_ptr<QTabletEvent>> m_contact; // apoyos aún sin presión de tinta
    QPointF m_panStartScreen;
    QPointF m_panStartVp;
};

} // namespace finily
