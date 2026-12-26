#pragma once

#include "engine/LibraryStore.h"
#include "ui/home/ObjectCard.h"

#include <optional>

namespace finily {

// Elemento en la papelera (mockup 09): el objeto apagado con un anillo de los días que
// le quedan (rojo si son menos de 5) y botones de restaurar / borrar al pasar el cursor.
class TrashCard : public ObjectCard {
    Q_OBJECT

public:
    explicit TrashCard(const TrashEntry& entry, QWidget* parent = nullptr);
    TrashCard(const TrashEntry& entry, const std::optional<NotebookMeta>& preDoc,
              const std::optional<FolderMeta>& preFolder, QWidget* parent = nullptr);

    const TrashEntry& entry() const { return m_entry; }
    int daysLeft() const;
    bool matchesSearch(const QString& needle) const;

signals:
    void restoreRequested(const QString& id);
    void restorePromptRequested(const finily::TrashEntry& entry);
    void deleteForeverRequested(const finily::TrashEntry& entry);

protected:
    bool isActionButtonAt(const QPointF& pos) const override;
    QColor tileColor() const override;
    void paintTile(QPainter& painter, const QRectF& tile) override;
    QString nameText() const override { return m_entry.name; }
    QString detailText() const override;
    void activate() override;
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QRectF restoreButtonRect() const;
    QRectF deleteButtonRect() const;

    TrashEntry m_entry;
    bool m_hasDoc = false;
    NotebookMeta m_doc;
    FolderMeta m_folder;
    int m_hoverBtn = 0; // 0 = ninguno, 1 = restaurar, 2 = eliminar
};

} // namespace finily
