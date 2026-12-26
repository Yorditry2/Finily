#include "ui/home/FolderCards.h"

#include "ui/home/LibraryObjects.h"

namespace finily {

FolderCard::FolderCard(const FolderMeta& meta, QWidget* parent)
    : ObjectCard(parent)
    , m_meta(meta) {}

void FolderCard::setMeta(const FolderMeta& meta) {
    m_meta = meta;
    update();
}

void FolderCard::setSheets(const QVector<QImage>& sheets) {
    m_sheets = sheets;
    update();
}

bool FolderCard::matchesSearch(const QString& needle) const {
    return needle.isEmpty() || m_meta.name.contains(needle, Qt::CaseInsensitive);
}

void FolderCard::paintTile(QPainter& painter, const QRectF& tile) {
    libobj::paintFolderIn(painter, tile, m_meta, isDropTarget() ? 1.0 : hoverProgress(), m_sheets,
                          isDropTarget() ? 1.0 : 0.0);
}

QString FolderCard::detailText() const {
    const int docs = m_meta.documentCount;
    const int subs = m_meta.directSubfolders;
    if (subs > 0 && docs > 0)
        return QStringLiteral("%1 carpetas, %2 documentos").arg(subs).arg(docs);
    if (subs > 0)
        return subs == 1 ? QStringLiteral("1 carpeta") : QStringLiteral("%1 carpetas").arg(subs);
    if (docs > 0)
        return docs == 1 ? QStringLiteral("1 documento") : QStringLiteral("%1 documentos").arg(docs);
    return QStringLiteral("Vacía");
}

} // namespace finily
