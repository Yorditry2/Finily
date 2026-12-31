#include "ui/HomeScreen.h"

#include "engine/LibraryStore.h"
#include "ui/Notices.h"
#include "ui/home/FolderCards.h"
#include "ui/home/GlassSheet.h"
#include "ui/home/HomeMenu.h"
#include "ui/home/HomeMotion.h"
#include "ui/home/HomeSidebar.h"
#include "ui/home/LibraryViews.h"
#include "ui/home/NotebookCards.h"
#include "ui/home/TrashCards.h"

#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QScrollArea>
#include <QUrl>

#include <algorithm>

namespace finily {

namespace {

bool isSupportedDropFile(const QString& path) {
    const QString ext = QFileInfo(path).suffix().toLower();
    return ext == QLatin1String("pdf") || ext == QLatin1String("finily")
        || ext == QLatin1String("png") || ext == QLatin1String("jpg")
        || ext == QLatin1String("jpeg") || ext == QLatin1String("webp");
}

QStringList droppedLocalFiles(const QMimeData* mime) {
    QStringList out;
    if (!mime || !mime->hasUrls())
        return out;
    for (const QUrl& url : mime->urls()) {
        if (!url.isLocalFile())
            continue;
        const QString p = url.toLocalFile();
        if (QFileInfo(p).isFile() && isSupportedDropFile(p))
            out.append(p);
    }
    return out;
}

} // namespace

// ------------------------------------------------------------ selección y arrastre

QString HomeScreen::keyForDoc(const QString& absPath) {
    return QStringLiteral("doc:") + absPath;
}

QString HomeScreen::keyForFolder(const QString& relPath) {
    return QStringLiteral("folder:") + relPath;
}

QString HomeScreen::keyForCard(const ObjectCard* card) const {
    if (const auto* fc = qobject_cast<const FolderCard*>(card))
        return keyForFolder(fc->meta().relativePath);
    if (const auto* nc = qobject_cast<const NotebookCard*>(card))
        return keyForDoc(nc->filePath());
    if (const auto* tc = qobject_cast<const TrashCard*>(card))
        return QStringLiteral("trash:") + tc->entry().id;
    return {};
}

QVector<ObjectCard*> HomeScreen::orderedCards() const {
    QVector<ObjectCard*> all;
    for (FolderCard* fc : m_folderCards) {
        if (fc && !fc->isHidden())
            all.append(fc);
    }
    for (NotebookCard* nc : m_cards) {
        if (nc && !nc->isHidden())
            all.append(nc);
    }
    for (TrashCard* tc : m_trashCards) {
        if (tc && !tc->isHidden())
            all.append(tc);
    }
    std::sort(all.begin(), all.end(), [](const ObjectCard* a, const ObjectCard* b) {
        if (a->y() != b->y())
            return a->y() < b->y();
        return a->x() < b->x();
    });
    return all;
}

void HomeScreen::handleCardSelectionClick(ObjectCard* card, Qt::KeyboardModifiers mods) {
    const QString key = keyForCard(card);
    if (key.isEmpty())
        return;
    if (mods & Qt::ShiftModifier) {
        const auto all = orderedCards();
        int fromIdx = -1, toIdx = -1;
        for (int i = 0; i < all.size(); ++i) {
            const QString k = keyForCard(all.at(i));
            if (k == m_lastClickedKey) fromIdx = i;
            if (k == key) toIdx = i;
        }
        if (fromIdx >= 0 && toIdx >= 0) {
            if (fromIdx > toIdx)
                std::swap(fromIdx, toIdx);
            if (!(mods & Qt::ControlModifier))
                m_selectedKeys.clear();
            for (int i = fromIdx; i <= toIdx; ++i)
                m_selectedKeys.insert(keyForCard(all.at(i)));
        } else {
            m_selectedKeys.insert(key);
        }
    } else if (mods & Qt::ControlModifier) {
        if (m_selectedKeys.contains(key))
            m_selectedKeys.remove(key);
        else
            m_selectedKeys.insert(key);
        m_lastClickedKey = key;
    } else {
        m_selectedKeys.clear();
        m_selectedKeys.insert(key);
        m_lastClickedKey = key;
    }
    m_selecting = true;
    updateHeaderAndEmptyState();
    relayoutGrid();
    syncCardSelectionVisuals();
}

void HomeScreen::setSelecting(bool on) {
    if (!on)
        m_selectedKeys.clear();
    if (m_selecting == on)
        return;
    m_selecting = on;
    updateHeaderAndEmptyState();
    relayoutGrid();
    syncCardSelectionVisuals();
}

void HomeScreen::selectAllVisible() {
    if (orderedCards().isEmpty())
        return;
    m_selectedKeys.clear();
    for (ObjectCard* card : orderedCards()) {
        const QString k = keyForCard(card);
        if (!k.isEmpty())
            m_selectedKeys.insert(k);
    }
    m_selecting = true;
    updateHeaderAndEmptyState();
    relayoutGrid();
    syncCardSelectionVisuals();
}

void HomeScreen::syncCardSelectionVisuals() {
    const auto sync = [this](ObjectCard* card) {
        if (!card)
            return;
        card->setPicking(m_selecting);
        card->setSelected(m_selectedKeys.contains(keyForCard(card)));
    };
    for (FolderCard* fc : m_folderCards)
        sync(fc);
    for (NotebookCard* nc : m_cards)
        sync(nc);
    for (TrashCard* tc : m_trashCards)
        sync(tc);
    if (!m_selectionBar || !m_scroll)
        return;
    bool overlayOpen = (m_menu && m_menu->isVisible()) || (m_confirm && m_confirm->isVisible());
    if (!overlayOpen) {
        for (auto* sheet : findChildren<GlassSheet*>(QString(), Qt::FindDirectChildrenOnly)) {
            if (sheet->isVisible()) {
                overlayOpen = true;
                break;
            }
        }
    }
    if (m_selecting && !overlayOpen) {
        const QPoint tl = m_scroll->mapTo(this, QPoint(0, 0));
        m_selectionBar->showFor(int(m_selectedKeys.size()), m_viewMode == ViewMode::Trash,
                                QRect(tl.x(), 0, m_scroll->width(), height()));
    } else {
        m_selectionBar->hide();
    }
}

void HomeScreen::startInternalDrag(ObjectCard* sourceCard, const QPoint& globalPos) {
    if (!sourceCard || m_viewMode == ViewMode::Trash)
        return;
    const QString sourceKey = keyForCard(sourceCard);
    if (sourceKey.isEmpty())
        return;

    m_dragDocPaths.clear();
    m_dragFolderRels.clear();
    if (m_selectedKeys.contains(sourceKey)) {
        for (FolderCard* fc : m_folderCards) {
            if (fc && m_selectedKeys.contains(keyForFolder(fc->meta().relativePath)))
                m_dragFolderRels.append(fc->meta().relativePath);
        }
        for (NotebookCard* nc : m_cards) {
            if (nc && m_selectedKeys.contains(keyForDoc(nc->filePath())))
                m_dragDocPaths.append(nc->filePath());
        }
    } else {
        if (auto* fc = qobject_cast<FolderCard*>(sourceCard))
            m_dragFolderRels.append(fc->meta().relativePath);
        else if (auto* nc = qobject_cast<NotebookCard*>(sourceCard))
            m_dragDocPaths.append(nc->filePath());
    }

    if (m_dragDocPaths.isEmpty() && m_dragFolderRels.isEmpty())
        return;

    m_internalDragging = true;
    m_dragSourceCard = sourceCard;
    m_dragSnap = sourceCard->grabVisualPixmap();
    sourceCard->installEventFilter(this);

    for (FolderCard* fc : m_folderCards) {
        if (fc && m_dragFolderRels.contains(fc->meta().relativePath))
            fc->setDimmed(true);
    }
    for (NotebookCard* nc : m_cards) {
        if (nc && m_dragDocPaths.contains(nc->filePath()))
            nc->setDimmed(true);
    }

    updateInternalDrag(globalPos);
}

SidebarDrop HomeScreen::updateDropTarget(const QPoint& globalPos) {
    SidebarDrop drop;
    if (m_sidebar && m_sidebar->isVisible())
        drop = m_sidebar->dropAt(globalPos);
    if (drop.kind == SidebarDrop::None && m_scroll->viewport()->rect().contains(m_scroll->viewport()->mapFromGlobal(globalPos))) {
        for (FolderCard* fc : m_folderCards) {
            if (fc && fc->isVisible() && !m_dragFolderRels.contains(fc->meta().relativePath)
                && fc->rect().contains(fc->mapFromGlobal(globalPos))) {
                drop = {SidebarDrop::Folder, fc->meta().relativePath, fc->meta().name};
                break;
            }
        }
    }

    if (drop.kind == SidebarDrop::Folder) {
        // Ni una carpeta dentro de sí misma, ni algo a la carpeta donde ya está.
        for (const QString& dragged : std::as_const(m_dragFolderRels))
            if (drop.id == dragged || drop.id.startsWith(dragged + QLatin1Char('/')))
                return clearDropTarget();
        const QString destDir = QDir::cleanPath(LibraryStore::resolveDirectory(drop.id));
        const bool allThere = m_dragFolderRels.isEmpty()
            && std::all_of(m_dragDocPaths.cbegin(), m_dragDocPaths.cend(), [&](const QString& path) {
                   return QDir::cleanPath(QFileInfo(path).absolutePath()) == destDir;
               });
        if (allThere)
            return clearDropTarget();
    }
    if (drop.kind == SidebarDrop::Tag && m_dragDocPaths.isEmpty()) // las carpetas no llevan etiquetas
        return clearDropTarget();

    for (FolderCard* fc : m_folderCards)
        if (fc)
            fc->setDropTarget(drop.kind == SidebarDrop::Folder && fc->meta().relativePath == drop.id);
    if (m_sidebar)
        m_sidebar->setDropHighlight(drop);
    return drop;
}

SidebarDrop HomeScreen::clearDropTarget() {
    for (FolderCard* fc : m_folderCards)
        if (fc)
            fc->setDropTarget(false);
    if (m_sidebar)
        m_sidebar->setDropHighlight({});
    return {};
}

void HomeScreen::updateInternalDrag(const QPoint& globalPos) {
    if (!m_internalDragging || !m_dragGhost)
        return;
    updateDropTarget(globalPos);
    const int count = int(m_dragDocPaths.size() + m_dragFolderRels.size());
    m_dragGhost->updateDrag(m_dragSnap, mapFromGlobal(globalPos), count, m_dark);
}

void HomeScreen::finishInternalDrag(const QPoint& globalPos, bool cancelled) {
    if (!m_internalDragging)
        return;
    m_internalDragging = false;
    if (m_dragSourceCard) {
        m_dragSourceCard->removeEventFilter(this);
        m_dragSourceCard = nullptr;
    }

    const SidebarDrop drop = cancelled ? SidebarDrop{} : updateDropTarget(globalPos);
    clearDropTarget();
    for (FolderCard* fc : m_folderCards) {
        if (fc)
            fc->setDimmed(false);
    }
    for (NotebookCard* nc : m_cards) {
        if (nc)
            nc->setDimmed(false);
    }
    if (m_dragGhost)
        m_dragGhost->clear();

    const QStringList docs = m_dragDocPaths;
    const QStringList folders = m_dragFolderRels;
    m_dragDocPaths.clear();
    m_dragFolderRels.clear();
    m_dragSnap = QPixmap();

    if (drop.kind == SidebarDrop::None)
        return;
    setSelecting(false);
    if (drop.kind == SidebarDrop::Folder) {
        PendingMoveTarget t;
        t.docPaths = docs;
        t.folderRels = folders;
        executeMoveTarget(t, drop.id, true);
    } else if (drop.kind == SidebarDrop::Tag) {
        addTagWithUndo(docs, drop.id, drop.name);
    } else if (drop.kind == SidebarDrop::Favorites) {
        setFavoritesWithUndo(docs, folders, true);
    } else {
        trashWithUndo(docs, folders);
    }
}

void HomeScreen::dragEnterEvent(QDragEnterEvent* event) {
    if (m_viewMode == ViewMode::Trash)
        return;
    const QStringList files = droppedLocalFiles(event->mimeData());
    if (files.isEmpty())
        return;
    event->acceptProposedAction();
    if (m_dropZone && m_scroll) {
        const QString target = (m_viewMode == ViewMode::Folder)
            ? QFileInfo(m_currentFolder).fileName()
            : QStringLiteral("Documentos");
        m_dropZone->setTargetName(target);
        m_dropZone->setDark(m_dark);
        placeDropZone();
        m_dropZone->show();
        m_dropZone->raise();
    }
}

void HomeScreen::dragMoveEvent(QDragMoveEvent* event) {
    if (!droppedLocalFiles(event->mimeData()).isEmpty())
        event->acceptProposedAction();
}

void HomeScreen::dragLeaveEvent(QDragLeaveEvent*) {
    if (m_dropZone)
        m_dropZone->hide();
}

void HomeScreen::dropEvent(QDropEvent* event) {
    if (m_dropZone)
        m_dropZone->hide();
    const QStringList files = droppedLocalFiles(event->mimeData());
    if (files.isEmpty())
        return;
    event->acceptProposedAction();
    const QString folder = (m_viewMode == ViewMode::Folder) ? m_currentFolder : QString();
    const QString targetDir = LibraryStore::resolveDirectory(folder);
    for (const QString& file : files) {
        const QString ext = QFileInfo(file).suffix().toLower();
        if (ext == QLatin1String("pdf")) {
            openPdfSheet(folder, file);
        } else if (ext == QLatin1String("finily")) {
            if (!targetDir.isEmpty()) {
                QDir().mkpath(targetDir);
                const QString dst = LibraryStore::uniqueNotebookPath(
                    targetDir, LibraryStore::sanitizeBaseName(QFileInfo(file).completeBaseName()));
                if (QFile::copy(file, dst)) {
                    refreshLibrary();
                    if (m_toast)
                        m_toast->showMessage(QStringLiteral("«%1» importado").arg(QFileInfo(dst).completeBaseName()),
                                             QStringLiteral("Abrir"), [this, dst] { emit openNotebookRequested(dst); });
                }
            }
        } else {
            importExternalImageFile(file, folder);
        }
    }
}


} // namespace finily
