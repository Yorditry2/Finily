#include "ui/home/TrashCards.h"

#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"
#include "ui/home/LibraryObjects.h"
#include "ui/home/NotebookCards.h"

#include <QApplication>
#include <QFileInfo>
#include <QFontMetrics>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>

namespace finily {

TrashCard::TrashCard(const TrashEntry& entry, QWidget* parent)
    : ObjectCard(parent)
    , m_entry(entry) {
    setShowMoreButton(false);

    const QString holder = QFileInfo(entry.itemPath).absolutePath();
    if (entry.isFolder) {
        for (const FolderMeta& f : LibraryStore::listFoldersInDirectories({holder}, QString())) {
            if (f.name == QFileInfo(entry.itemPath).fileName())
                m_folder = f;
        }
    } else {
        for (const NotebookMeta& m : LibraryStore::listNotebooksInDirectories({holder}, QString())) {
            if (QFileInfo(m.path).fileName() == QFileInfo(entry.itemPath).fileName()) {
                m_doc = m;
                m_hasDoc = true;
            }
        }
    }
}

TrashCard::TrashCard(const TrashEntry& entry, const std::optional<NotebookMeta>& preDoc,
                     const std::optional<FolderMeta>& preFolder, QWidget* parent)
    : ObjectCard(parent)
    , m_entry(entry) {
    setShowMoreButton(false);
    if (preFolder.has_value()) {
        m_folder = *preFolder;
    } else if (preDoc.has_value()) {
        m_doc = *preDoc;
        m_hasDoc = true;
    }
}

int TrashCard::daysLeft() const {
    const int retention = LibraryStore::trashRetentionDays();
    if (retention <= 0)
        return -1;
    const qint64 used = m_entry.deletedAt.daysTo(QDateTime::currentDateTimeUtc());
    return int(std::max<qint64>(0, retention - used));
}

bool TrashCard::matchesSearch(const QString& needle) const {
    return needle.isEmpty() || m_entry.name.contains(needle, Qt::CaseInsensitive);
}

// Dos botones redondos en la esquina del dibujo, como la estrella de favorito.
QRectF TrashCard::deleteButtonRect() const {
    const QRectF v = tile();
    return QRectF(v.right() - 8.0 - 32.0, v.bottom() - 8.0 - 32.0, 32.0, 32.0);
}

QRectF TrashCard::restoreButtonRect() const {
    return deleteButtonRect().translated(-38.0, 0.0);
}

bool TrashCard::isActionButtonAt(const QPointF& pos) const {
    return !isPicking() && hoverProgress() > 0.35
        && (restoreButtonRect().contains(pos) || deleteButtonRect().contains(pos));
}

QColor TrashCard::tileColor() const {
    return m_hasDoc && isBoardDocument(m_doc) ? effectiveThemeConfig(m_doc.theme, m_doc.customBackground).background
                                              : ObjectCard::tileColor();
}

void TrashCard::paintTile(QPainter& painter, const QRectF& tile) {
    painter.setOpacity(painter.opacity() * 0.55); // apagado: el nombre sí se lee entero
    if (m_entry.isFolder)
        libobj::paintFolderIn(painter, tile, m_folder, 0.0);
    else if (m_hasDoc)
        paintDocumentTile(painter, tile, m_doc, m_dark);
}

QString TrashCard::detailText() const {
    const int d = daysLeft();
    QString base;
    if (d < 0)
        base = QStringLiteral("Eliminado el %1").arg(QLocale(QLocale::Spanish).toString(m_entry.deletedAt.toLocalTime().date(),
                                                                                       QStringLiteral("d MMM")));
    else if (d == 0)
        base = QStringLiteral("Se borra hoy");
    else if (d == 1)
        base = QStringLiteral("Queda 1 día");
    else
        base = QStringLiteral("Quedan %1 días").arg(d);

    if (m_entry.isFolder && m_folder.documentCount > 0) {
        const QString items = m_folder.documentCount == 1
            ? QStringLiteral("1 elemento")
            : QStringLiteral("%1 elementos").arg(m_folder.documentCount);
        return QStringLiteral("%1 · %2").arg(base, items);
    }
    return base;
}

void TrashCard::activate() {
    emit selectionClicked(this, Qt::NoModifier);
}

void TrashCard::paintEvent(QPaintEvent* event) {
    ObjectCard::paintEvent(event);
    if (isPicking() || hoverProgress() <= 0.35)
        return;

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.setOpacity(std::clamp((hoverProgress() - 0.35) / 0.65, 0.0, 1.0));
    const auto action = [&](const QRectF& r, const QString& icon, const QColor& ink, bool hovered) {
        p.setPen(Qt::NoPen);
        p.setBrush(hovered ? QColor(58, 58, 64) : QColor(20, 20, 23, 225));
        p.drawEllipse(r);
        paintUiIcon(&p, r.adjusted(7.5, 7.5, -7.5, -7.5), icon, ink);
    };
    action(restoreButtonRect(), QStringLiteral("restore"), Qt::white, m_hoverBtn == 1);
    action(deleteButtonRect(), QStringLiteral("trash"), sheetColors(true).danger, m_hoverBtn == 2);
}

void TrashCard::mouseMoveEvent(QMouseEvent* event) {
    int btn = 0;
    if (hoverProgress() > 0.35) {
        if (restoreButtonRect().contains(event->position()))
            btn = 1;
        else if (deleteButtonRect().contains(event->position()))
            btn = 2;
    }
    if (btn != m_hoverBtn) {
        m_hoverBtn = btn;
        update();
    }
    ObjectCard::mouseMoveEvent(event);
}

void TrashCard::leaveEvent(QEvent* event) {
    m_hoverBtn = 0;
    ObjectCard::leaveEvent(event);
}

void TrashCard::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && !isPicking() && !isDraggingOut() && hoverProgress() > 0.35
        && rect().contains(event->pos())) {
        if (restoreButtonRect().contains(event->position())) {
            emit restoreRequested(m_entry.id);
            event->accept();
            return;
        }
        if (deleteButtonRect().contains(event->position())) {
            emit deleteForeverRequested(m_entry);
            event->accept();
            return;
        }
    }
    ObjectCard::mouseReleaseEvent(event);
}

void TrashCard::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && !isPicking() && !isActionButtonAt(event->position())) {
        emit restorePromptRequested(m_entry);
        event->accept();
        return;
    }
    ObjectCard::mouseDoubleClickEvent(event);
}

} // namespace finily
