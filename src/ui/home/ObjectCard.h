#pragma once

#include "ui/home/HomeTheme.h"

#include <QPixmap>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QVector>
#include <QWidget>

class QLineEdit;
class QPropertyAnimation;
class QTimer;
class QVariantAnimation;

namespace finily {

// Tarjeta de la rejilla del Inicio: el mismo marco para documentos, carpetas y papelera.
// Las subclases solo pintan lo que va dentro.
class ObjectCard : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal hoverProgress READ hoverProgress WRITE setHoverProgress)

public:
    explicit ObjectCard(QWidget* parent = nullptr);

    qreal hoverProgress() const { return m_hover; }
    void setHoverProgress(qreal v);
    void playPopIn();

    virtual void setPalette(const HomePalette& pal, bool dark);

    void setSelected(bool on);
    bool isSelected() const { return m_selected; }
    void setDropTarget(bool on);
    bool isDropTarget() const { return m_dropTarget; }
    void setDimmed(bool on);
    bool isDimmed() const { return m_dimmed; }
    void setFavoriteBadge(bool on);
    bool hasFavoriteBadge() const { return m_favoriteBadge; }
    void setFavoriteButton(bool on); // estrella al pasar el cursor (y siempre si ya es favorito)
    void setDots(const QVector<QColor>& dots); // etiquetas, delante de la fecha
    void setPicking(bool on); // modo «Seleccionar»: círculo para marcar; tocar elige
    bool isPicking() const { return m_picking; }
    void setShowDetail(bool show);
    bool showDetail() const { return m_showDetail; }
    void setShowMoreButton(bool show);
    bool showMoreButton() const { return m_showMoreButton; }

    QPixmap grabVisualPixmap() const;
    QRect visualRectInCard() const;

    // Renombrar en línea (F2): un campo sobre el nombre; Enter o clic fuera guarda, Esc cancela.
    void beginRename();
    void setRenameError(const QString& message);
    bool isRenaming() const { return m_renameEdit != nullptr; }

    // Búsqueda (mockup 09): resalta la coincidencia en el nombre y muestra la
    // ruta («Clases › Física») en lugar de la fecha.
    void setHighlight(const QString& needle);
    void setDetailOverride(const QString& detail);
    QString displayName() const { return nameText(); }
    void open() { activate(); }

signals:
    void menuRequested(const QPoint& globalPos);
    void favoriteToggled(finily::ObjectCard* card);
    void renameCommitted(const QString& newName);
    void selectionClicked(finily::ObjectCard* card, Qt::KeyboardModifiers modifiers);
    void dragStarted(finily::ObjectCard* card, const QPoint& globalPos);

protected:
    QRectF tile() const;
    virtual QColor tileColor() const;
    virtual qreal contentOpacity() const { return m_dimmed ? 0.55 : 1.0; }
    virtual bool isActionButtonAt(const QPointF& pos) const;
    virtual void paintTile(QPainter& painter, const QRectF& tile) = 0;
    virtual QString nameText() const = 0;
    virtual QString detailText() const = 0;
    virtual void activate() = 0;
    // Texto inicial del campo al renombrar (por defecto, el nombre visible).
    virtual QString renameText() const { return nameText(); }
    bool isDraggingOut() const { return m_draggingOut; }

    void paintEvent(QPaintEvent* event) override;
    bool event(QEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

    HomePalette m_pal = homePaletteFor(false);
    bool m_dark = false;

private:
    void paintFrame(QPainter& painter);
    QRectF moreButtonRect() const;
    QRectF starRect() const;
    void openRenameEditor(const QString& initialText);
    void updateRenameStyle();
    void finishRename(bool commit);

    qreal m_hover = 0.0;
    qreal m_appearOpacity = 1.0;

    QPropertyAnimation* m_hoverAnim = nullptr;
    QVariantAnimation* m_appearFadeAnim = nullptr;

    bool m_selected = false;
    bool m_dropTarget = false;
    bool m_dimmed = false;
    bool m_favoriteBadge = false;
    bool m_favoriteButton = false;
    bool m_picking = false;
    QVector<QColor> m_dots;
    bool m_showDetail = true;
    bool m_showMoreButton = true;

    bool m_canStartDrag = false;
    bool m_draggingOut = false;
    bool m_longPressed = false;
    QPoint m_pressPos;
    QTimer* m_longPressTimer = nullptr;

    QLineEdit* m_renameEdit = nullptr;
    QString m_renameError;
    QString m_lastRenameAttempt;
    QString m_highlight;
    QString m_detailOverride;
    bool m_hasDetailOverride = false;
};

} // namespace finily
