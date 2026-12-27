#include "ui/HomeScreen.h"
#include "ui/Notices.h"
#include "ui/FileDialogs.h"

#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/LibraryStore.h"
#include "engine/NotebookDocument.h"
#include "engine/PdfEngine.h"
#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"
#include "ui/home/FolderCards.h"
#include "ui/home/HomeMenu.h"
#include "ui/home/HomeMotion.h"
#include "ui/home/HomeSidebar.h"
#include "ui/home/HomeTheme.h"
#include "ui/home/LibraryObjects.h"
#include "ui/home/LibraryViews.h"
#include "ui/home/MoveToSheet.h"
#include "ui/home/NewBoardSheet.h"
#include "ui/home/NewFolderSheet.h"
#include "ui/home/NewNotebookSheet.h"
#include "ui/home/NotebookCards.h"
#include "ui/home/SheetWidgets.h"
#include "ui/home/TrashCards.h"

#include <QApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPdfDocument>
#include <QPointer>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <future>

#ifdef Q_OS_ANDROID
#include "platform/AndroidPlatform.h"
#endif

namespace finily {

// «Nueva etiqueta» / «Etiqueta»: nombre y color; al editar, también se puede eliminar.
class TagSheet : public GlassSheet {
public:
    explicit TagSheet(QWidget* parent)
        : GlassSheet(parent) {
        setCardWidth(400);
        setBodyMargins(20, 0, 20, 24);
        bodyLayout()->setSpacing(0);
        m_name = makeSheetName(QStringLiteral("Nombre"), cardWidget());
        m_name->setMaxLength(40);
        connect(m_name, &QLineEdit::returnPressed, this, [this] { onConfirmed(); });
        bodyLayout()->addWidget(m_name);
        bodyLayout()->addWidget(makeSheetLabel(QStringLiteral("Color"), cardWidget()));
        m_dots = new ColorDots(cardWidget());
        QVector<QColor> colors;
        for (int i = 0; i < LibraryStore::kCoverColorCount; ++i)
            colors.append(tokens::folderColor(i).body2);
        m_dots->setColors(colors, coverColorNames());
        connect(m_dots, &ColorDots::picked, this, [this](int i) {
            m_color = i;
            m_dots->setCurrent(i);
        });
        bodyLayout()->addWidget(m_dots);
        m_removeGap = new QWidget(cardWidget());
        m_removeGap->setFixedHeight(18);
        bodyLayout()->addWidget(m_removeGap);
        m_remove = new FormGroup(cardWidget());
        m_remove->addRow(QStringLiteral("Eliminar etiqueta"));
        m_remove->setDanger(true);
        connect(m_remove, &FormGroup::rowClicked, this, [this] {
            closeSheet(true);
            if (m_onRemove)
                m_onRemove();
        });
        bodyLayout()->addWidget(m_remove);
    }

    // `accept` devuelve false si ese nombre no sirve: la hoja sigue abierta.
    void ask(const QString& name, int color, bool dark, std::function<bool(const QString&, int)> accept,
             std::function<void()> remove = {}) {
        m_accept = std::move(accept);
        m_onRemove = std::move(remove);
        m_color = color;
        configureHeader(name.isEmpty() ? QStringLiteral("Nueva etiqueta") : QStringLiteral("Editar etiqueta"),
                        name.isEmpty() ? QStringLiteral("Crear") : QStringLiteral("Guardar"));
        m_name->setText(name);
        m_dots->setCurrent(color, false);
        m_remove->setVisible(bool(m_onRemove));
        m_removeGap->setVisible(bool(m_onRemove));
        openSheet(homePaletteFor(dark), dark);
        m_name->setFocus();
        m_name->selectAll();
    }

protected:
    void onConfirmed() override {
        const QString name = m_name->text().trimmed();
        if (name.isEmpty() || !m_accept || !m_accept(name, m_color)) {
            m_name->setFocus();
            m_name->selectAll();
            return;
        }
        closeSheet(true);
    }

private:
    QLineEdit* m_name = nullptr;
    ColorDots* m_dots = nullptr;
    FormGroup* m_remove = nullptr;
    QWidget* m_removeGap = nullptr;
    int m_color = 0;
    std::function<bool(const QString&, int)> m_accept;
    std::function<void()> m_onRemove;
};

namespace {

class PdfDropArea final : public SheetPiece {
public:
    explicit PdfDropArea(QWidget* parent) : SheetPiece(parent) {
        setMinimumHeight(300);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
    }

    void setPreview(const QPixmap& pix, const QString& msg = {}) {
        m_pixmap = pix;
        m_message = msg;
        update();
    }

    std::function<void()> clicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        begin(p);
        if (!m_pixmap.isNull()) {
            const QSizeF sz = QSizeF(m_pixmap.size()).scaled(width() - 24.0, height() - 24.0, Qt::KeepAspectRatio);
            const QRectF target((width() - sz.width()) / 2.0, (height() - sz.height()) / 2.0, sz.width(), sz.height());
            QPainterPath clip;
            clip.addRoundedRect(target, 6.0, 6.0);
            p.save();
            p.setClipPath(clip);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.drawPixmap(target, m_pixmap, QRectF(m_pixmap.rect()));
            p.restore();
            p.setPen(QPen(m_c.sep, 0.75));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(target.adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);
            return;
        }
        const QRectF box = QRectF(rect()).adjusted(2.0, 2.0, -2.0, -2.0);
        p.setPen(QPen(m_c.sep, 2.0, Qt::DashLine));
        p.setBrush(underMouse() ? QBrush(m_c.fill) : QBrush(Qt::NoBrush));
        p.drawRoundedRect(box, 24.0, 24.0);
        paintUiIcon(&p, QRectF(box.center().x() - 23.0, box.center().y() - 52.0, 46.0, 46.0),
                    QStringLiteral("pdf"), m_c.text2);
        QFont bf = QApplication::font();
        bf.setPixelSize(17);
        bf.setWeight(QFont::DemiBold);
        p.setFont(bf);
        p.setPen(m_c.text);
        const QString title = m_message.isEmpty() ? QStringLiteral("Elige un PDF") : m_message;
        p.drawText(QRectF(box.left() + 16, box.center().y() + 8, box.width() - 32, 26), Qt::AlignCenter, title);
        if (m_message.isEmpty() && shortcuts::kKeyboard) {
            QFont sf = QApplication::font();
            sf.setPixelSize(14);
            p.setFont(sf);
            p.setPen(m_c.text2);
            p.drawText(QRectF(box.left() + 16, box.center().y() + 34, box.width() - 32, 22), Qt::AlignCenter,
                       QStringLiteral("o suéltalo aquí"));
        }
    }

    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && clicked)
            clicked();
    }

private:
    QPixmap m_pixmap;
    QString m_message;
};

class PdfImportSheet final : public GlassSheet {
public:
    explicit PdfImportSheet(QWidget* parent) : GlassSheet(parent) {
        configureHeader(QStringLiteral("Importar PDF"), QStringLiteral("Importar"));
        setCardWidth(880);
        setCardHeight(540);
        setBodyMargins(22, 4, 22, 18);
        setAcceptDrops(true);

        auto* row = new QHBoxLayout;
        row->setSpacing(22);
        bodyLayout()->addLayout(row, 1);

        auto* previewColumn = new QVBoxLayout;
        previewColumn->setSpacing(18);
        row->addLayout(previewColumn, 1);
        previewColumn->addStretch();
        m_drop = new PdfDropArea(cardWidget());
        m_drop->clicked = [this] { pickFile(); };
        previewColumn->addWidget(m_drop);
        m_name = makeSheetName(QStringLiteral("PDF"), cardWidget());
        m_name->setMaximumWidth(300);
        m_name->setMinimumWidth(300);
        m_name->hide();
        previewColumn->addWidget(m_name, 0, Qt::AlignHCenter);
        previewColumn->addStretch();
        connect(m_name, &QLineEdit::returnPressed, this, [this] {
            if (validateBeforeAccept()) onConfirmed();
        });

        auto* options = new QVBoxLayout;
        options->setSpacing(0);
        row->addLayout(options, 1);
        options->addWidget(makeSheetLabel(QStringLiteral("Dónde guardarlo"), cardWidget()));
        m_placeRows = new FormGroup(cardWidget());
        m_placeRows->addRow(QStringLiteral("Carpeta"));
        m_placeRows->addRow(QStringLiteral("Etiqueta"));
        options->addWidget(m_placeRows);
        connect(m_placeRows, &FormGroup::rowClicked, this, [this](int r) { openRow(r); });

        m_infoLabel = makeSheetLabel(QStringLiteral("Contenido"), cardWidget());
        m_infoLabel->hide();
        options->addWidget(m_infoLabel);
        m_infoGroup = new FormGroup(cardWidget());
        m_infoGroup->addRow(QStringLiteral("Páginas"));
        m_infoGroup->hide();
        options->addWidget(m_infoGroup);
        options->addStretch();

        m_locPop = new LocationPopover(parent);
        connect(m_locPop, &LocationPopover::picked, this, [this](const QString& rel) {
            m_folder = rel;
            refreshRows();
        });
        m_tagPop = new TagPickPopover(parent);
        connect(m_tagPop, &TagPickPopover::selectionChanged, this, [this](const QStringList& ids) {
            m_tagIds = ids;
            refreshRows();
        });
        connect(m_tagPop, &TagPickPopover::newTagRequested, this, [this](const QString& name) {
            if (tagCreateRequested)
                tagCreateRequested(name);
        });
    }

    void setFolders(const QVector<FolderMeta>& folders) { m_folders = folders; }
    void setTags(const QVector<TagInfo>& tags) {
        m_tags = tags;
        m_tagPop->setTags(tags);
        refreshRows();
    }

    void open(const QString& folder, const QStringList& tagIds, const HomePalette& colors, bool dark) {
        m_folder = folder;
        m_tagIds = tagIds;
        m_path.clear();
        m_pageCount = 0;
        m_name->clear();
        m_name->hide();
        m_infoLabel->hide();
        m_infoGroup->hide();
        m_drop->setPreview({});
        m_locPop->setDark(dark);
        m_tagPop->setDark(dark);
        refreshRows();
        setConfirmEnabled(false);
        openSheet(colors, dark);
    }

    void loadFile(const QString& path) {
        QPdfDocument pdf;
        if (pdf.load(path) != QPdfDocument::Error::None || pdf.pageCount() == 0) {
            m_path.clear();
            m_pageCount = 0;
            m_name->hide();
            m_infoLabel->hide();
            m_infoGroup->hide();
            m_drop->setPreview({}, QStringLiteral("No se pudo abrir ese PDF"));
            setConfirmEnabled(false);
            return;
        }
        m_path = path;
        m_pageCount = pdf.pageCount();
        const QSize size = pdf.pagePointSize(0).toSize().scaled(340, 320, Qt::KeepAspectRatio);
        m_drop->setPreview(QPixmap::fromImage(pdf.render(0, size)));
        m_name->setText(QFileInfo(path).completeBaseName());
        m_name->show();
        m_infoLabel->show();
        m_infoGroup->setValue(0, QString::number(m_pageCount));
        m_infoGroup->show();
        setConfirmEnabled(true);
    }

    std::function<void(const QString&, const QString&, const QString&, const QStringList&)> submitted;
    std::function<void(const QString&)> tagCreateRequested;

protected:
    bool validateBeforeAccept() override { return !m_path.isEmpty(); }

    void onClosing() override {
        m_locPop->closePopover();
        m_tagPop->closePopover();
    }

    void hideEvent(QHideEvent* event) override {
        m_locPop->hide();
        m_tagPop->hide();
        GlassSheet::hideEvent(event);
    }

    void onConfirmed() override {
        closeSheet(true);
        submitted(m_path, m_folder, m_name->text().trimmed(), m_tagIds);
    }

    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->mimeData()->hasUrls())
            event->acceptProposedAction();
    }

    void dropEvent(QDropEvent* event) override {
        for (const auto& url : event->mimeData()->urls()) {
            if (url.isLocalFile()
                && QFileInfo(url.toLocalFile()).suffix().compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0) {
                loadFile(url.toLocalFile());
                event->acceptProposedAction();
                return;
            }
        }
    }

private:
    void pickFile() {
        const QString path = files::open(this, QStringLiteral("Importar PDF"), {},
                                                          QStringLiteral("Archivos PDF (*.pdf)"));
        if (!path.isEmpty())
            loadFile(path);
    }

    void openRow(int row) {
        const bool wasOpen = (row == 0 && m_locPop->isVisible() && !m_locPop->isClosing())
            || (row == 1 && m_tagPop->isVisible() && !m_tagPop->isClosing());
        m_locPop->closePopover();
        m_tagPop->closePopover();
        if (wasOpen || !parentWidget())
            return;
        const QRect anchor = m_placeRows->rowRectIn(parentWidget(), row);
        if (row == 0) {
            m_locPop->setEntries(locationEntries(m_folders, QStringLiteral("Ninguna")));
            m_locPop->setCurrent(m_folder);
            m_locPop->popup(anchor);
        } else {
            m_tagPop->setTags(m_tags);
            m_tagPop->setSelectedTags(m_tagIds);
            m_tagPop->popup(anchor);
        }
    }

    void refreshRows() {
        m_placeRows->setValue(0, m_folder.isEmpty() ? QStringLiteral("Ninguna")
                                                    : m_folder.section(QLatin1Char('/'), -1));
        m_placeRows->setValue(1, tagSummary(m_tags, m_tagIds));
    }

    PdfDropArea* m_drop = nullptr;
    QLineEdit* m_name = nullptr;
    FormGroup* m_placeRows = nullptr;
    QLabel* m_infoLabel = nullptr;
    FormGroup* m_infoGroup = nullptr;
    LocationPopover* m_locPop = nullptr;
    TagPickPopover* m_tagPop = nullptr;
    QVector<FolderMeta> m_folders;
    QVector<TagInfo> m_tags;
    QString m_folder;
    QStringList m_tagIds;
    QString m_path;
    int m_pageCount = 0;
};

} // namespace

void HomeScreen::openPdfSheet(const QString& folder, const QString& pdfPath) {
    if (!m_pdfSheet) {
        auto* sheet = new PdfImportSheet(this);
        sheet->submitted = [this](const QString& path, const QString& destination, const QString& name,
                                  const QStringList& tagIds) {
            startPdfImport(path, destination, name, tagIds);
        };
        sheet->tagCreateRequested = [this, sheet](const QString& name) {
            const TagInfo created = LibraryStore::createTag(name);
            if (!created.id.isEmpty()) {
                refreshLibrary();
                sheet->setTags(m_allTags);
            }
        };
        m_pdfSheet = sheet;
    }
    auto* sheet = static_cast<PdfImportSheet*>(m_pdfSheet);
    sheet->setFolders(m_allFolders);
    sheet->setTags(m_allTags);
    const QStringList initialTags = (m_viewMode == ViewMode::Tag && !m_currentTagId.isEmpty())
        ? QStringList{m_currentTagId} : QStringList{};
    sheet->open(folder, initialTags, homePaletteFor(m_dark), m_dark);
    if (!pdfPath.isEmpty())
        sheet->loadFile(pdfPath);
}

namespace {

QVector<HomeMenuItem> buildTagSubmenu(const QVector<TagInfo>& allTags,
                                      const QStringList& activeIds,
                                      const std::function<void(const QString&, bool)>& onToggle,
                                      const std::function<void()>& onNewTag) {
    QVector<HomeMenuItem> sub;
    for (const TagInfo& t : allTags) {
        const bool on = activeIds.contains(t.id);
        const QColor dot = tokens::folderColor(t.colorIndex).body2;
        sub << HomeMenuItem::check(t.name, on, dot,
                                   [onToggle, tid = t.id](bool checked) { onToggle(tid, checked); },
                                   true);
    }
    if (!allTags.isEmpty())
        sub << HomeMenuItem::sep();
    sub << HomeMenuItem::act(QStringLiteral("plus"), QStringLiteral("Nueva etiqueta…"), onNewTag);
    return sub;
}

} // namespace

// ------------------------------------------------------------ menús contextuales

void HomeScreen::showNotebookMenu(NotebookCard* card, const QPoint& globalPos) {
    if (!card || !m_menu)
        return;
    const NotebookMeta meta = card->meta();
    const QPointer<NotebookCard> guard(card);

    QVector<HomeMenuItem> items;
    items << HomeMenuItem::act(QStringLiteral("pen"), QStringLiteral("Renombrar"),
                               [guard] { if (guard) guard->beginRename(); }, QStringLiteral("F2"));
    items << HomeMenuItem::act(QStringLiteral("copy"), QStringLiteral("Duplicar"),
                               [this, path = meta.path] { duplicateNotebooks({path}); },
                               QStringLiteral("Ctrl D"));
    items << moveMenuItem({{meta.path}, {}});
    if (meta.pageFormat != PageFormat::Infinite && meta.kind != DocumentKind::Presentation
        && !meta.hasPdf) {
        items << HomeMenuItem::act(QStringLiteral("cover"), QStringLiteral("Cambiar portada"), [this, meta] {
            m_notebookSheet->openEditCover(meta, homePaletteFor(m_dark), m_dark);
        });
    } else if (meta.pageFormat == PageFormat::Infinite && !meta.hasPdf) {
        items << HomeMenuItem::act(QStringLiteral("palette"), QStringLiteral("Fondo y plantilla"), [this, meta] {
            m_boardSheet->openEditStyle(meta, homePaletteFor(m_dark), m_dark);
        });
    }
    items << HomeMenuItem::act(QStringLiteral("export"), QStringLiteral("Exportar como PDF"),
                               [this, path = meta.path] { exportNotebooksToPdf({path}); });
    items << HomeMenuItem::act(QStringLiteral("grid"), QStringLiteral("Elegir varios"), [this, key = keyForDoc(meta.path)] {
        m_selectedKeys.clear();
        m_selectedKeys.insert(key);
        setSelecting(true);
    });

    HomeMenuItem tags = HomeMenuItem::act(QStringLiteral("tag"), QStringLiteral("Etiquetas"), {});
    tags.children = buildTagSubmenu(
        m_allTags, LibraryStore::documentTags(meta.path),
        [this, path = meta.path](const QString& tagId, bool on) {
            LibraryStore::setDocumentTag(path, tagId, on);
            refreshLibrary();
        },
        [this, path = meta.path] { promptNewTag({path}); });
    items << tags;

    items << HomeMenuItem::sep();
    HomeMenuItem trash = HomeMenuItem::act(
        QStringLiteral("trash"), QStringLiteral("Eliminar"),
        [this, path = meta.path, name = meta.title] { moveToTrash(path, name, false); },
        QStringLiteral("Supr"));
    trash.danger = true;
    items << trash;
    popupForCard(card, globalPos, items);
}

void HomeScreen::popupForCard(ObjectCard* card, const QPoint& globalPos, const QVector<HomeMenuItem>& items) {
    if (!card) {
        m_menu->popup(mapFromGlobal(globalPos), items);
        return;
    }
    const QRect visual = card->visualRectInCard();
    m_menu->popupBeside(card->grabVisualPixmap(), QRect(card->mapTo(this, visual.topLeft()), visual.size()), items);
}

void HomeScreen::showFolderMenu(const FolderMeta& meta, const QPoint& globalPos, ObjectCard* card) {
    if (!m_menu)
        return;
    const QPointer<ObjectCard> guard(card);
    const QString rel = meta.relativePath;

    QVector<HomeMenuItem> items;
    items << HomeMenuItem::act(QStringLiteral("pen"), QStringLiteral("Renombrar"), [this, guard, meta] {
        if (guard)
            guard->beginRename();
        else
            m_folderSheet->openEdit(meta, homePaletteFor(m_dark), m_dark);
    }, QStringLiteral("F2"));

    items << HomeMenuItem::act(QStringLiteral("palette"), QStringLiteral("Cambiar icono"), [this, meta] {
        m_folderSheet->openEdit(meta, homePaletteFor(m_dark), m_dark);
    });
    items << HomeMenuItem::act(QStringLiteral("folderPlus"), QStringLiteral("Nueva subcarpeta"), [this, rel] {
        m_folderSheet->setFolders(m_allFolders);
        m_folderSheet->openCreate(rel, homePaletteFor(m_dark), m_dark);
    });

    items << moveMenuItem({{}, {rel}});
    if (!card) { // en la barra lateral no hay estrella que tocar
        const bool fav = LibraryStore::isFolderFavorite(rel);
        items << HomeMenuItem::act(
            QStringLiteral("star"), fav ? QStringLiteral("Quitar de favoritos") : QStringLiteral("Favorito"),
            [this, rel, fav] { setFavoritesWithUndo({}, {rel}, !fav); });
    } else {
        items << HomeMenuItem::act(QStringLiteral("grid"), QStringLiteral("Elegir varios"), [this, key = keyForFolder(rel)] {
            m_selectedKeys.clear();
            m_selectedKeys.insert(key);
            setSelecting(true);
        });
    }
    items << HomeMenuItem::sep();
    HomeMenuItem swatches;
    swatches.kind = HomeMenuItem::Kind::Swatches;
    swatches.swatchCurrent = meta.colorIndex;
    swatches.swatchPicked = [this, rel, icon = meta.iconIndex](int color) {
        LibraryStore::updateFolderStyle(rel, color, icon);
        refreshLibrary();
    };
    items << swatches;

    items << HomeMenuItem::sep();
    HomeMenuItem trash = HomeMenuItem::act(
        QStringLiteral("trash"), QStringLiteral("Eliminar"),
        [this, rel, name = meta.name] {
            moveToTrash(LibraryStore::resolveDirectory(rel), name, true);
        },
        QStringLiteral("Supr"));
    trash.danger = true;
    items << trash;
    popupForCard(card, globalPos, items);
}

void HomeScreen::showTrashMenu(TrashCard* card, const QPoint& globalPos) {
    if (!card || !m_menu)
        return;
    if (m_selectedKeys.size() > 1 && m_selectedKeys.contains(keyForCard(card))) {
        QVector<HomeMenuItem> items;
        items << HomeMenuItem::header(QStringLiteral("%1 elegidos").arg(m_selectedKeys.size()));
        items << HomeMenuItem::act(QStringLiteral("restore"), QStringLiteral("Restaurar"),
                                   [this] { runSelectionAction(SelectionBar::Restore); });
        items << HomeMenuItem::sep();
        HomeMenuItem del = HomeMenuItem::act(QStringLiteral("trash"), QStringLiteral("Borrar para siempre"),
                                             [this] { runSelectionAction(SelectionBar::Erase); });
        del.danger = true;
        items << del;
        m_menu->popup(mapFromGlobal(globalPos), items);
        return;
    }
    const TrashEntry entry = card->entry();
    QVector<HomeMenuItem> items;
    items << HomeMenuItem::act(QStringLiteral("restore"), QStringLiteral("Restaurar"),
                               [this, id = entry.id] { restoreFromTrash(id); });
    items << HomeMenuItem::act(QStringLiteral("grid"), QStringLiteral("Elegir varios"), [this, key = keyForCard(card)] {
        m_selectedKeys.clear();
        m_selectedKeys.insert(key);
        setSelecting(true);
    });
    items << HomeMenuItem::sep();
    HomeMenuItem del = HomeMenuItem::act(QStringLiteral("trash"), QStringLiteral("Borrar para siempre"),
                                         [this, entry] { deleteForever(entry); });
    del.danger = true;
    items << del;
    popupForCard(card, globalPos, items);
}

QVector<HomeMenuItem> HomeScreen::sortItems() {
    QVector<HomeMenuItem> items;
    const bool trash = m_viewMode == ViewMode::Trash;
    const QVector<int> sorts = trash ? QVector<int>{LibraryFilter::Recent, LibraryFilter::Name}
                                     : QVector<int>{LibraryFilter::Recent, LibraryFilter::Name, LibraryFilter::Created, LibraryFilter::Largest};
    for (int s : sorts) {
        items << HomeMenuItem::check(
            LibraryFilter::sortLabel(s), m_filter.sort == s, QColor(),
            [this, s](bool) {
                LibraryFilter f = m_filter;
                f.sort = s;
                setLibraryFilter(f);
            },
            false);
    }
    if (!trash)
        items << HomeMenuItem::sep() << HomeMenuItem::act(QStringLiteral("filter"), QStringLiteral("Más filtros"), [this] { openFilterPanel(); });
    return items;
}

void HomeScreen::showSortMenu(const QPoint& globalPos) {
    m_menu->popup(mapFromGlobal(globalPos), sortItems());
}

void HomeScreen::cardMenu(ObjectCard* card, const QPoint& globalPos) {
    if (m_selectedKeys.size() > 1 && m_selectedKeys.contains(keyForCard(card)))
        showMultiSelectMenu(globalPos);
    else if (auto* fc = qobject_cast<FolderCard*>(card))
        showFolderMenu(fc->meta(), globalPos, fc);
    else if (auto* nc = qobject_cast<NotebookCard*>(card))
        showNotebookMenu(nc, globalPos);
}

QHash<QString, QVector<QImage>> HomeScreen::folderSheets(const QVector<NotebookMeta>& docs,
                                                         const QVector<FolderMeta>& folders) {
    QHash<QString, QVector<QImage>> out;
    QSet<QString> wanted;
    for (const FolderMeta& f : folders)
        wanted.insert(f.relativePath);
    for (const NotebookMeta& d : docs)
        if (wanted.contains(d.folderRelativePath) && out[d.folderRelativePath].size() < 3)
            out[d.folderRelativePath].append(libobj::folderSheet(d));
    return out;
}

void HomeScreen::showMultiSelectMenu(const QPoint& globalPos) {
    if (!m_menu || m_selectedKeys.isEmpty())
        return;

    QStringList docPaths;
    QStringList folderRels;
    bool anyNotFav = false;
    for (FolderCard* fc : m_folderCards) {
        if (fc && m_selectedKeys.contains(keyForFolder(fc->meta().relativePath))) {
            folderRels.append(fc->meta().relativePath);
            if (!LibraryStore::isFolderFavorite(fc->meta().relativePath))
                anyNotFav = true;
        }
    }
    for (NotebookCard* nc : m_cards) {
        if (nc && m_selectedKeys.contains(keyForDoc(nc->filePath()))) {
            docPaths.append(nc->filePath());
            if (!LibraryStore::isDocumentFavorite(nc->filePath()))
                anyNotFav = true;
        }
    }
    const int count = int(docPaths.size() + folderRels.size());
    if (count == 0)
        return;

    QVector<HomeMenuItem> items;
    items << HomeMenuItem::header(QStringLiteral("%1 elegidos").arg(count));
    items << moveMenuItem({docPaths, folderRels});
    items << HomeMenuItem::act(
        QStringLiteral("star"),
        anyNotFav ? QStringLiteral("Favorito") : QStringLiteral("Quitar de favoritos"),
        [this] { toggleFavoriteForSelection(); });

    if (!docPaths.isEmpty()) {
        items << HomeMenuItem::act(QStringLiteral("copy"), QStringLiteral("Duplicar"), [this, docPaths] {
            setSelecting(false);
            duplicateNotebooks(docPaths);
        });
        HomeMenuItem tagsItem = HomeMenuItem::act(QStringLiteral("tag"), QStringLiteral("Etiquetas"), {});
        QStringList commonTags = LibraryStore::documentTags(docPaths.first());
        for (const QString& path : docPaths) {
            const auto tags = LibraryStore::documentTags(path);
            commonTags.removeIf([&](const QString& id) { return !tags.contains(id); });
        }
        tagsItem.children = buildTagSubmenu(
            m_allTags, commonTags,
            [this, docPaths](const QString& tagId, bool on) {
                for (const QString& p : docPaths)
                    LibraryStore::setDocumentTag(p, tagId, on);
                refreshLibrary();
            },
            [this, docPaths] { promptNewTag(docPaths); });
        items << tagsItem;

        items << HomeMenuItem::act(QStringLiteral("export"), QStringLiteral("Exportar como PDF"), [this, docPaths] {
            setSelecting(false);
            exportNotebooksToPdf(docPaths);
        });
    }
    items << HomeMenuItem::sep();
    HomeMenuItem trash = HomeMenuItem::act(
        QStringLiteral("trash"), QStringLiteral("Eliminar"),
        [this] { runSelectionAction(SelectionBar::Trash); }, QStringLiteral("Supr"));
    trash.danger = true;
    items << trash;
    m_menu->popup(mapFromGlobal(globalPos), items);
}

void HomeScreen::showTagMenu(const TagInfo& tag, const QPoint& globalPos) {
    if (!m_menu)
        return;
    QVector<HomeMenuItem> items;
    items << HomeMenuItem::act(QStringLiteral("pen"), QStringLiteral("Renombrar"), [this, tag] { editTag(tag); });
    HomeMenuItem swatches;
    swatches.kind = HomeMenuItem::Kind::Swatches;
    swatches.swatchCurrent = tag.colorIndex;
    swatches.swatchPicked = [this, tid = tag.id](int color) {
        LibraryStore::setTagColor(tid, color);
        refreshLibrary();
    };
    items << swatches;
    items << HomeMenuItem::sep();
    HomeMenuItem del = HomeMenuItem::act(QStringLiteral("trash"), QStringLiteral("Eliminar etiqueta"),
                                         [this, tag] { deleteTagWithUndo(tag); });
    del.danger = true;
    items << del;
    m_menu->popup(mapFromGlobal(globalPos), items);
}

// ------------------------------------------------------------ acciones

HomeMenuItem HomeScreen::moveMenuItem(const PendingMoveTarget& target) {
    auto item = HomeMenuItem::act(QStringLiteral("folderMove"), QStringLiteral("Mover a carpeta"), {});
    const QString root = QDir::cleanPath(LibraryStore::resolveDirectory({}));
    QHash<QString, QString> relByDir;
    for (const FolderMeta& f : std::as_const(m_allFolders))
        relByDir.insert(QDir::cleanPath(f.absolutePath), f.relativePath);
    QSet<QString> currentPlaces;
    for (const QString& path : target.docPaths)
        currentPlaces.insert(relByDir.value(QDir::cleanPath(QFileInfo(path).absolutePath())));
    for (const QString& rel : target.folderRels)
        currentPlaces.insert(rel.contains(QLatin1Char('/')) ? rel.section(QLatin1Char('/'), 0, -2) : QString());
    const QString commonPlace = currentPlaces.size() == 1 ? *currentPlaces.cbegin() : QStringLiteral("\x01");
    const bool anyNested = std::any_of(currentPlaces.cbegin(), currentPlaces.cend(),
                                       [](const QString& rel) { return !rel.isEmpty(); });

    const auto add = [&](const QString& name, const QString& destination, const QColor& color = {}) {
        const bool alreadyHere = (commonPlace == destination);
        HomeMenuItem row;
        if (alreadyHere) {
            row = HomeMenuItem::check(name, true, color, [this, target, destination](bool) {
                setSelecting(false);
                executeMoveTarget(target, destination, true);
            });
            row.icon = QStringLiteral("folder");
        } else {
            row = HomeMenuItem::act(QStringLiteral("folder"), name, [this, target, destination] {
                setSelecting(false);
                executeMoveTarget(target, destination, true);
            });
            row.dotColor = color;
        }
        item.children << row;
    };

    if (anyNested)
        add(QStringLiteral("Sin carpeta"), {});
    int shown = 0;
    for (const FolderMeta& folder : std::as_const(m_allFolders)) {
        const QString& rel = folder.relativePath;
        const bool invalid = std::any_of(target.folderRels.cbegin(), target.folderRels.cend(), [&](const QString& moving) {
            return rel == moving || rel.startsWith(moving + QLatin1Char('/'));
        });
        if (invalid)
            continue;
        if (shown++ >= 7) {
            item.children << HomeMenuItem::act(QStringLiteral("folder"), QStringLiteral("Ver todas las carpetas…"), [this, target] {
                openMoveSheetFor(target.docPaths, target.folderRels);
            });
            break;
        }
        add(rel, rel, tokens::folderColor(folder.colorIndex).body2);
    }
    if (!item.children.isEmpty())
        item.children << HomeMenuItem::sep();
    item.children << HomeMenuItem::act(QStringLiteral("plus"), QStringLiteral("Nueva carpeta…"), [this, target] {
        m_pendingMove = target;
        m_moveIntoNewFolder = true;
        m_folderSheet->setFolders(m_allFolders);
        m_folderSheet->openCreate({}, homePaletteFor(m_dark), m_dark);
    });
    return item;
}

void HomeScreen::openMoveSheetFor(const QStringList& docPaths, const QStringList& folderRels) {
    if (!m_moveSheet)
        return;
    m_pendingMove = PendingMoveTarget{docPaths, folderRels};

    // Dónde está ahora cada cosa: si es el mismo sitio, esa carpeta no se ofrece.
    QHash<QString, QString> relByDir;
    for (const FolderMeta& f : std::as_const(m_allFolders))
        relByDir.insert(QDir::cleanPath(f.absolutePath), f.relativePath);
    QSet<QString> places;
    for (const QString& p : docPaths)
        places.insert(relByDir.value(QDir::cleanPath(QFileInfo(p).absolutePath())));
    for (const QString& r : folderRels)
        places.insert(r.contains(QLatin1Char('/')) ? r.section(QLatin1Char('/'), 0, -2) : QString());

    MoveToSheet::Request request;
    request.count = int(docPaths.size() + folderRels.size());
    request.currentRel = places.size() == 1 ? *places.cbegin() : QString();
    request.insideFolder = std::any_of(places.cbegin(), places.cend(), [](const QString& r) { return !r.isEmpty(); });
    request.movingFolders = folderRels;
    // Primero las carpetas a las que más recientemente se movió algo.
    const QStringList recent = LibraryStore::recentMoveFolders();
    QVector<FolderMeta> ordered = m_allFolders;
    std::stable_sort(ordered.begin(), ordered.end(), [&](const FolderMeta& x, const FolderMeta& y) {
        const auto rank = [&](const FolderMeta& f) {
            const qsizetype i = recent.indexOf(f.relativePath);
            return i < 0 ? recent.size() : i;
        };
        return rank(x) < rank(y);
    });
    m_moveSheet->openMove(request, ordered, folderSheets(LibraryStore::listAllNotebooksRecursive(), m_allFolders),
                          homePaletteFor(m_dark), m_dark);
}

void HomeScreen::executeMoveTarget(const PendingMoveTarget& target, const QString& destRel,
                                   bool showUndoToast) {
    struct MovedDoc { QString newPath; QString oldAbsDir; };
    struct MovedFolder { QString newRel; QString oldParentRel; QString oldAbs; QString newAbs; };
    QVector<MovedDoc> movedDocs;
    QVector<MovedFolder> movedFolders;

    for (const QString& path : target.docPaths) {
        const QString oldDir = QFileInfo(path).absolutePath();
        QString newPath, err;
        if (LibraryStore::moveNotebookToFolder(path, destRel, &newPath, &err)) {
            if (newPath != path)
                emit notebookMoved(path, newPath);
            movedDocs.append({newPath, oldDir});
        } else if (!err.isEmpty()) {
            showError(err);
        }
    }

    for (const QString& rel : target.folderRels) {
        const QString oldParent = QFileInfo(rel).path() == QLatin1String(".") ? QString() : QFileInfo(rel).path();
        QString newRel, oldAbs, newAbs, err;
        if (LibraryStore::moveFolder(rel, destRel, &newRel, &oldAbs, &newAbs, &err)) {
            if (m_currentFolder == rel)
                m_currentFolder = newRel;
            else if (m_currentFolder.startsWith(rel + QLatin1Char('/')))
                m_currentFolder = newRel + m_currentFolder.mid(rel.size());
            if (oldAbs != newAbs)
                emit folderRenamed(oldAbs, newAbs);
            movedFolders.append({newRel, oldParent, oldAbs, newAbs});
        } else if (!err.isEmpty()) {
            showError(err);
        }
    }

    if (movedDocs.isEmpty() && movedFolders.isEmpty())
        return;

    if (!destRel.isEmpty())
        LibraryStore::recordRecentMoveFolder(destRel);
    refreshLibrary();

    if (showUndoToast && m_toast) {
        const QString where = QFileInfo(destRel).fileName();
        const int n = int(movedDocs.size() + movedFolders.size());
        m_toast->showMessage(
            destRel.isEmpty() ? QStringLiteral("Fuera de la carpeta")
            : n == 1          ? QStringLiteral("Ahora está en %1").arg(where)
                              : QStringLiteral("%1 en %2").arg(n).arg(where), QStringLiteral("Deshacer"),
            [this, movedDocs, movedFolders] {
                for (const auto& d : movedDocs) {
                    QString back, err2;
                    if (LibraryStore::moveNotebookToDirectory(d.newPath, d.oldAbsDir, &back, &err2))
                        emit notebookMoved(d.newPath, back);
                }
                for (const auto& f : movedFolders) {
                    QString backRel, oldA, newA, err2;
                    if (LibraryStore::moveFolder(f.newRel, f.oldParentRel, &backRel, &oldA, &newA, &err2))
                        emit folderRenamed(oldA, newA);
                }
                refreshLibrary();
            },
            QStringLiteral("folderMove"));
    }
}

void HomeScreen::renameNotebookTo(const QString& oldPath, const QString& name, NotebookCard* card) {
    const QString clean = LibraryStore::sanitizeBaseName(name);
    if (!clean.isEmpty()) {
        const QString target = QDir(QFileInfo(oldPath).absolutePath()).filePath(clean + QStringLiteral(".finily"));
        if (target != oldPath && QFileInfo::exists(target)) {
            if (card)
                card->setRenameError(QStringLiteral("Ya existe un documento llamado «%1»").arg(clean));
            else
                showError(QStringLiteral("Ya existe un documento con ese nombre."));
            return;
        }
    }
    QString newPath, err;
    if (!LibraryStore::renameNotebook(oldPath, name, &newPath, &err)) {
        showError(err.isEmpty() ? QStringLiteral("No se pudo renombrar.") : err);
        refreshLibrary();
        return;
    }
    if (newPath != oldPath)
        emit notebookRenamed(oldPath, newPath);
    refreshLibrary();
}

void HomeScreen::renameFolderTo(const QString& relPath, const QString& name, FolderCard* card) {
    const QString clean = LibraryStore::sanitizeBaseName(name);
    if (!clean.isEmpty()) {
        const QString parentRel = QFileInfo(relPath).path() == QLatin1String(".") ? QString() : QFileInfo(relPath).path();
        const QString parentAbs = LibraryStore::resolveDirectory(parentRel);
        const QString oldAbs = LibraryStore::resolveDirectory(relPath);
        const QString targetAbs = QDir(parentAbs).filePath(clean);
        if (targetAbs != oldAbs && QFileInfo::exists(targetAbs)) {
            if (card)
                card->setRenameError(QStringLiteral("Ya existe una carpeta llamada «%1»").arg(clean));
            else
                showError(QStringLiteral("Ya existe una carpeta con ese nombre."));
            return;
        }
    }
    QString newRel, oldAbs, newAbs, err;
    if (!LibraryStore::renameFolder(relPath, name, &newRel, &oldAbs, &newAbs, &err)) {
        showError(err.isEmpty() ? QStringLiteral("No se pudo renombrar la carpeta.") : err);
        refreshLibrary();
        return;
    }
    if (newRel != relPath) {
        if (m_currentFolder == relPath)
            m_currentFolder = newRel;
        else if (m_currentFolder.startsWith(relPath + QLatin1Char('/')))
            m_currentFolder = newRel + m_currentFolder.mid(relPath.size());
        emit folderRenamed(oldAbs, newAbs);
    }
    refreshLibrary();
}

void HomeScreen::duplicateNotebooks(const QStringList& paths) {
    int count = 0;
    QString lastNew;
    for (const QString& path : paths) {
        QString out, err;
        if (LibraryStore::duplicateNotebook(path, &out, &err)) {
            ++count;
            lastNew = out;
        } else if (!err.isEmpty()) {
            showError(err);
        }
    }
    if (count > 0) {
        refreshLibrary();
        if (NotebookCard* nc = notebookCardFor(lastNew))
            nc->playPopIn();
        if (m_toast) {
            m_toast->showMessage(
                count == 1 ? QStringLiteral("Se duplicó «%1»").arg(QFileInfo(lastNew).completeBaseName())
                           : QStringLiteral("Se duplicaron %1 documentos").arg(count),
                {}, {}, QStringLiteral("copy"));
        }
    }
}

void HomeScreen::toggleFavoriteForCard(ObjectCard* card) {
    if (!card)
        return;
    if (auto* fc = qobject_cast<FolderCard*>(card)) {
        const bool next = !LibraryStore::isFolderFavorite(fc->meta().relativePath);
        LibraryStore::setFolderFavorite(fc->meta().relativePath, next);
    } else if (auto* nc = qobject_cast<NotebookCard*>(card)) {
        const bool next = !LibraryStore::isDocumentFavorite(nc->filePath());
        LibraryStore::setDocumentFavorite(nc->filePath(), next);
    }
    refreshLibrary();
}

void HomeScreen::toggleFavoriteForSelection() {
    runSelectionAction(SelectionBar::Favorite);
}

void HomeScreen::exportNotebooksToPdf(const QStringList& paths) {
    if (paths.isEmpty())
        return;
    if (paths.size() == 1) {
        const QString base = QFileInfo(paths.first()).completeBaseName();
        const QString dest = files::save(
            this, QStringLiteral("Exportar como PDF"),
            QDir::home().filePath(base + QStringLiteral(".pdf")),
            QStringLiteral("Documentos PDF (*.pdf)"));
        if (dest.isEmpty())
            return;
        QString err;
        if (!LibraryStore::exportNotebookToPdf(paths.first(), dest, &err)) {
            showError(err.isEmpty() ? QStringLiteral("No se pudo exportar a PDF.") : err);
            return;
        }
        if (m_toast)
            m_toast->showMessage(files::savedNotice(QStringLiteral("PDF exportado: «%1»").arg(QFileInfo(dest).fileName())),
                                 {}, {}, QStringLiteral("export"));
        return;
    }

    const QString destDir = files::folder(
        this, QStringLiteral("Elegir carpeta para exportar %1 PDF").arg(paths.size()),
        QDir::homePath());
    if (destDir.isEmpty())
        return;
    int exported = 0;
    for (const QString& p : paths) {
        // No se pisa nada que ya estuviera en la carpeta.
        const QString base = QFileInfo(p).completeBaseName();
        QString out = QDir(destDir).filePath(base + QStringLiteral(".pdf"));
        for (int copy = 2; QFileInfo::exists(out); ++copy)
            out = QDir(destDir).filePath(QStringLiteral("%1 (%2).pdf").arg(base).arg(copy));
        if (LibraryStore::exportNotebookToPdf(p, out))
            ++exported;
    }
    if (m_toast)
        m_toast->showMessage(files::savedNotice(QStringLiteral("Exportados %1 de %2 PDF").arg(exported).arg(paths.size())),
                             {}, {}, QStringLiteral("export"));
}

// Sin confirmación: el aviso ofrece «Deshacer» unos segundos (DESIGN.md, principio 7).
void HomeScreen::moveToTrash(const QString& absolutePath, const QString& displayName,
                             bool isFolder) {
    // La miniatura se toma antes: al mover el archivo la tarjeta desaparece.
    ObjectCard* source = nullptr;
    for (NotebookCard* nc : std::as_const(m_cards))
        if (nc && !isFolder && nc->filePath() == absolutePath)
            source = nc;
    for (FolderCard* fc : std::as_const(m_folderCards))
        if (fc && isFolder && LibraryStore::resolveDirectory(fc->meta().relativePath) == absolutePath)
            source = fc;
    QPixmap shot;
    QRect from;
    if (source && source->isVisible()) {
        shot = source->grabVisualPixmap();
        const QRect visual = source->visualRectInCard();
        from = QRect(source->mapTo(this, visual.topLeft()), visual.size());
    }
    QString id, err;
    if (!LibraryStore::moveToTrash(absolutePath, &id, &err)) {
        showError(err.isEmpty() ? QStringLiteral("No se pudo mover a la papelera.") : err);
        return;
    }
    if (isFolder)
        emit folderDeleted(absolutePath);
    else
        emit notebookDeleted(absolutePath);

    refreshLibrary();
    if (!shot.isNull())
        flyToTrash(shot, from);

    if (m_toast) {
        const QString msg = isFolder ? QStringLiteral("%1 y su contenido, en la papelera").arg(displayName)
                                     : QStringLiteral("En la papelera");
        m_toast->showMessage(msg, QStringLiteral("Deshacer"), [this, id] { restoreFromTrash(id); },
                             QStringLiteral("trash"));
    }
}

// Lo borrado vuela hasta la papelera, que abre la tapa para recibirlo.
void HomeScreen::flyToTrash(const QPixmap& shot, const QRect& from) {
    if (!m_sidebar || !m_sidebar->isVisible())
        return;
    auto* fly = new QLabel(this);
    fly->setAttribute(Qt::WA_TransparentForMouseEvents);
    fly->setScaledContents(true);
    fly->setPixmap(shot);
    fly->setGeometry(from);
    fly->show();
    fly->raise();
    const QPoint target = m_sidebar->mapTo(this, m_sidebar->trashIconCenter());
    auto* move = new QPropertyAnimation(fly, "geometry", fly);
    move->setDuration(tokens::motion::Travel);
    move->setEasingCurve(tokens::motion::glide());
    move->setStartValue(from);
    const QSize small = from.size().scaled(18, 18, Qt::KeepAspectRatio);
    move->setEndValue(QRect(target - QPoint(small.width() / 2, small.height() / 2), small));
    m_sidebar->setTrashOpen(true);
    connect(move, &QPropertyAnimation::finished, this, [this, fly] {
        fly->deleteLater();
        m_sidebar->setTrashOpen(false);
    });
    move->start();
}

void HomeScreen::selectedItems(QStringList* docPaths, QStringList* folderRels) const {
    for (FolderCard* fc : m_folderCards)
        if (fc && m_selectedKeys.contains(keyForFolder(fc->meta().relativePath)))
            folderRels->append(fc->meta().relativePath);
    for (NotebookCard* nc : m_cards)
        if (nc && m_selectedKeys.contains(keyForDoc(nc->filePath())))
            docPaths->append(nc->filePath());
}

void HomeScreen::trashWithUndo(const QStringList& docPaths, const QStringList& folderRels) {
    if (docPaths.size() + folderRels.size() == 1) {
        if (folderRels.size() == 1)
            moveToTrash(LibraryStore::resolveDirectory(folderRels.first()),
                        QFileInfo(folderRels.first()).fileName(), true);
        else
            moveToTrash(docPaths.first(), QFileInfo(docPaths.first()).completeBaseName(), false);
        return;
    }

    QStringList trashedIds;
    for (const QString& rel : folderRels) {
        const QString abs = LibraryStore::resolveDirectory(rel);
        QString id;
        if (LibraryStore::moveToTrash(abs, &id)) {
            emit folderDeleted(abs);
            trashedIds.append(id);
        }
    }
    for (const QString& p : docPaths) {
        QString id;
        if (LibraryStore::moveToTrash(p, &id)) {
            emit notebookDeleted(p);
            trashedIds.append(id);
        }
    }
    refreshLibrary();
    if (!trashedIds.isEmpty() && m_toast) {
        m_toast->showMessage(QStringLiteral("%1 en la papelera").arg(trashedIds.size()), QStringLiteral("Deshacer"),
                             [this, trashedIds] {
                                 for (const QString& id : trashedIds)
                                     LibraryStore::restoreFromTrash(id);
                                 refreshLibrary();
                             });
    }
}

void HomeScreen::addTagWithUndo(const QStringList& docPaths, const QString& tagId, const QString& tagName) {
    QStringList changed; // las que ya la tenían no se tocan, ni al deshacer
    for (const QString& p : docPaths)
        if (!LibraryStore::documentTags(p).contains(tagId) && LibraryStore::setDocumentTag(p, tagId, true))
            changed.append(p);
    refreshLibrary();
    if (!m_toast)
        return;
    if (changed.isEmpty()) {
        m_toast->showMessage(QStringLiteral("Ya tenía la etiqueta %1").arg(tagName));
        return;
    }
    m_toast->showMessage(QStringLiteral("Etiqueta %1 añadida").arg(tagName), QStringLiteral("Deshacer"),
                         [this, changed, tagId] {
                             for (const QString& p : changed)
                                 LibraryStore::setDocumentTag(p, tagId, false);
                             refreshLibrary();
                         });
}

void HomeScreen::setFavoritesWithUndo(const QStringList& docPaths, const QStringList& folderRels, bool on) {
    QStringList docs, folders;
    for (const QString& p : docPaths)
        if (LibraryStore::isDocumentFavorite(p) != on && LibraryStore::setDocumentFavorite(p, on))
            docs.append(p);
    for (const QString& r : folderRels)
        if (LibraryStore::isFolderFavorite(r) != on && LibraryStore::setFolderFavorite(r, on))
            folders.append(r);
    refreshLibrary();
    if (!m_toast)
        return;
    if (docs.isEmpty() && folders.isEmpty()) {
        m_toast->showMessage(QStringLiteral("Ya estaba en favoritos"));
        return;
    }
    m_toast->showMessage(on ? QStringLiteral("En favoritos") : QStringLiteral("Fuera de favoritos"),
                         QStringLiteral("Deshacer"), [this, docs, folders, on] {
                             for (const QString& p : docs)
                                 LibraryStore::setDocumentFavorite(p, !on);
                             for (const QString& r : folders)
                                 LibraryStore::setFolderFavorite(r, !on);
                             refreshLibrary();
                         });
}

void HomeScreen::runSelectionAction(SelectionBar::Action action) {
    if (m_viewMode == ViewMode::Trash) {
        QVector<TrashEntry> chosen;
        for (TrashCard* tc : std::as_const(m_trashCards))
            if (tc && m_selectedKeys.contains(keyForCard(tc)))
                chosen.append(tc->entry());
        if (chosen.isEmpty())
            return;
        const int n = int(chosen.size());
        if (action == SelectionBar::Restore) {
            int done = 0;
            QString err;
            for (const TrashEntry& e : std::as_const(chosen))
                done += LibraryStore::restoreFromTrash(e.id, nullptr, &err) ? 1 : 0;
            setSelecting(false);
            refreshLibrary();
            if (done < n)
                showError(err.isEmpty() ? QStringLiteral("No se pudo restaurar todo.") : err);
            else if (m_toast)
                m_toast->showMessage(n == 1 ? QStringLiteral("Restaurado") : QStringLiteral("%1 restaurados").arg(n));
        } else if (action == SelectionBar::Erase && n == 1) {
            deleteForever(chosen.first());
        } else if (action == SelectionBar::Erase) {
            m_confirm->ask(QStringLiteral("¿Borrar %1 elementos?").arg(n), QStringLiteral("No podrás recuperarlos."),
                           QStringLiteral("Borrar"), [this, chosen] {
                               QString err;
                               for (const TrashEntry& e : chosen)
                                   LibraryStore::deleteFromTrash(e.id, &err);
                               setSelecting(false);
                               refreshLibrary();
                               if (!err.isEmpty())
                                   showError(err);
                           });
        }
        return;
    }

    QStringList docs, folders;
    selectedItems(&docs, &folders);
    const int n = int(docs.size() + folders.size());
    if (n == 0)
        return;
    const QPoint anchor = m_selectionBar->anchorFor(action);
    switch (action) {
        case SelectionBar::Move:
            m_menu->popup(anchor, moveMenuItem({docs, folders}).children);
            break;
        case SelectionBar::Tag: {
            if (docs.isEmpty()) {
                m_toast->showMessage(QStringLiteral("Las carpetas no llevan etiquetas"));
                break;
            }
            QVector<HomeMenuItem> items;
            for (const TagInfo& t : std::as_const(m_allTags)) {
                HomeMenuItem it = HomeMenuItem::act({}, t.name, [this, docs, t] {
                    setSelecting(false);
                    addTagWithUndo(docs, t.id, t.name);
                });
                it.dotColor = tokens::folderColor(t.colorIndex).body2;
                items << it;
            }
            items << HomeMenuItem::act(QStringLiteral("plus"), QStringLiteral("Nueva etiqueta…"),
                                       [this, docs] { promptNewTag(docs); });
            m_menu->popup(anchor, items);
            break;
        }
        case SelectionBar::Favorite: {
            const bool allFav = std::all_of(docs.cbegin(), docs.cend(), &LibraryStore::isDocumentFavorite)
                && std::all_of(folders.cbegin(), folders.cend(), &LibraryStore::isFolderFavorite);
            setSelecting(false);
            setFavoritesWithUndo(docs, folders, !allFav);
            break;
        }
        case SelectionBar::Trash:
            setSelecting(false);
            trashWithUndo(docs, folders);
            break;
        default:
            showMultiSelectMenu(mapToGlobal(anchor));
            break;
    }
}

void HomeScreen::restoreFromTrash(const QString& id) {
    QString restored, err;
    if (!LibraryStore::restoreFromTrash(id, &restored, &err)) {
        showError(err.isEmpty() ? QStringLiteral("No se pudo restaurar.") : err);
        return;
    }
    refreshLibrary();

    if (m_viewMode == ViewMode::Trash && m_toast) {
        m_toast->showMessage(QStringLiteral("«%1» se restauró").arg(QFileInfo(restored).completeBaseName()),
                             {}, {}, QStringLiteral("restore"));
    }
}

void HomeScreen::promptRestoreFromTrash(const TrashEntry& entry) {
    if (!m_confirm)
        return;
    m_confirm->ask(QStringLiteral("¿Restaurar «%1»?").arg(entry.name),
                   entry.originalRelative.isEmpty()
                       ? QStringLiteral("Volverá a Documentos.")
                       : QStringLiteral("Volverá a «%1».").arg(entry.originalRelative),
                   QStringLiteral("Restaurar"), [this, id = entry.id] { restoreFromTrash(id); }, false);
}

void HomeScreen::deleteForever(const TrashEntry& entry) {
    m_confirm->ask(QStringLiteral("¿Borrar «%1»?").arg(entry.name),
                   entry.isFolder ? QStringLiteral("Se borrará con todo lo que tiene dentro. No podrás recuperarla.")
                                  : QStringLiteral("No podrás recuperarlo."),
                   QStringLiteral("Borrar"), [this, id = entry.id] {
                       QString err;
                       if (!LibraryStore::deleteFromTrash(id, &err))
                           showError(err.isEmpty() ? QStringLiteral("No se pudo eliminar.") : err);
                       refreshLibrary();
                   });
}

void HomeScreen::askEmptyTrash() {
    const QVector<TrashEntry> all = LibraryStore::listTrash();
    if (all.isEmpty())
        return;
    const int n = int(all.size());
    const bool folders = std::any_of(all.begin(), all.end(), [](const TrashEntry& e) { return e.isFolder; });
    const QString what = folders ? (n == 1 ? QStringLiteral("1 carpeta") : QStringLiteral("%1 elementos").arg(n))
                                 : (n == 1 ? QStringLiteral("1 documento") : QStringLiteral("%1 documentos").arg(n));
    m_confirm->ask(QStringLiteral("¿Vaciar la papelera?"),
                   (n == 1 ? QStringLiteral("Se borrará %1 para siempre.") : QStringLiteral("Se borrarán %1 para siempre."))
                       .arg(what),
                   QStringLiteral("Vaciar"), [this] {
                       LibraryStore::emptyTrash();
                       refreshLibrary();
                   });
}

GlassSheet* HomeScreen::tagSheet() const {
    return m_tagSheet;
}

void HomeScreen::promptNewTag(const QStringList& attachDocPaths) {
    if (!m_tagSheet)
        m_tagSheet = new TagSheet(this);
    m_tagSheet->ask({}, int(m_allTags.size()) % LibraryStore::kCoverColorCount, m_dark,
                    [this, attachDocPaths](const QString& name, int color) {
                        const TagInfo tag = LibraryStore::createTag(name, color);
                        if (tag.id.isEmpty())
                            return false;
                        if (attachDocPaths.isEmpty()) {
                            refreshLibrary();
                        } else {
                            setSelecting(false);
                            addTagWithUndo(attachDocPaths, tag.id, tag.name);
                        }
                        return true;
                    });
}

void HomeScreen::editTag(const TagInfo& tag) {
    if (!m_tagSheet)
        m_tagSheet = new TagSheet(this);
    m_tagSheet->ask(
        tag.name, tag.colorIndex, m_dark,
        [this, tag](const QString& name, int color) {
            if (name != tag.name && !LibraryStore::renameTag(tag.id, name))
                return false; // ya hay otra con ese nombre
            if (color != tag.colorIndex)
                LibraryStore::setTagColor(tag.id, color);
            refreshLibrary();
            return true;
        },
        [this, tag] { deleteTagWithUndo(tag); });
}

void HomeScreen::deleteTagWithUndo(const TagInfo& tag) {
    const QStringList affectedDocs = LibraryStore::deleteTag(tag.id);
    if (m_viewMode == ViewMode::Tag && m_currentTagId == tag.id) {
        m_viewMode = ViewMode::Todos;
        m_currentTagId.clear();
    }
    refreshLibrary();
    if (m_toast) {
        m_toast->showMessage(
            QStringLiteral("Etiqueta eliminada"),
            QStringLiteral("Deshacer"),
            [this, tag, affectedDocs] {
                LibraryStore::restoreTag(tag, affectedDocs);
                refreshLibrary();
            },
            QStringLiteral("tag"));
    }
}

void HomeScreen::startPdfImport(const QString& pdfPath, const QString& folderRelativePath, const QString& name,
                                const QStringList& tagIds) {
    if (pdfPath.isEmpty())
        return;
    const QString base = LibraryStore::sanitizeBaseName(name.isEmpty() ? QFileInfo(pdfPath).completeBaseName() : name);
    const QString safeBase = base.isEmpty() ? QStringLiteral("PDF importado") : base;
    const QString targetDir = LibraryStore::resolveDirectory(folderRelativePath);
    if (targetDir.isEmpty()) {
        showError(QStringLiteral("No se encontró la carpeta de destino."));
        return;
    }

    auto* placeholder = new ImportingCard(safeBase, m_gridContent);
    placeholder->setDark(m_dark);
    m_importingCards.append(placeholder);
    updateHeaderAndEmptyState();
    relayoutGrid();

    if (m_pdfCancelFlag)
        m_pdfCancelFlag->store(true);
    if (m_pdfImportFuture.valid())
        m_pdfImportFuture.wait();
    m_pdfCancelFlag = std::make_shared<std::atomic_bool>(false);
    const auto cancelToken = m_pdfCancelFlag;

    if (m_toast) {
        m_toast->showProgress(QStringLiteral("Importando «%1»").arg(QFileInfo(pdfPath).fileName()),
                              0, 1, [cancelToken] { cancelToken->store(true); });
    }

    const QPointer<HomeScreen> selfGuard(this);
    const QPointer<ImportingCard> phGuard(placeholder);
    const QString fileLabel = QFileInfo(pdfPath).fileName();
    const auto alive = m_alive;

    m_pdfImportFuture = std::async(
        std::launch::async,
        [this, alive, selfGuard, phGuard, cancelToken, pdfPath, targetDir, safeBase, fileLabel, tagIds] {
            auto postUi = [this, alive](auto fn) {
                if (!alive->load())
                    return;
                QMetaObject::invokeMethod(this, std::move(fn), Qt::QueuedConnection);
            };

            QPdfDocument doc;
            const auto err = doc.load(pdfPath);
            if (err != QPdfDocument::Error::None || doc.pageCount() <= 0) {
                postUi([selfGuard, phGuard] {
                    if (!selfGuard)
                        return;
                    if (phGuard) {
                        selfGuard->m_importingCards.removeOne(phGuard.data());
                        phGuard->deleteLater();
                    }
                    if (selfGuard->m_toast)
                        selfGuard->m_toast->showMessage(QStringLiteral("No se pudo importar el PDF (archivo protegido o dañado)"),
                                                        {}, {}, QStringLiteral("alert"));
                    selfGuard->updateHeaderAndEmptyState();
                    selfGuard->relayoutGrid();
                });
                return;
            }

            const int total = doc.pageCount();
            const QString absPdfPath = QFileInfo(pdfPath).absoluteFilePath();
            constexpr int kEagerPreviewPages = 4;
            const int progressStep = std::max(1, total / 30);
            QVector<ImageItem> pages;
            pages.reserve(total);
            for (int i = 0; i < total; ++i) {
                if (cancelToken->load() || !alive->load())
                    break;
                const QSizeF points = doc.pagePointSize(i);
                if (points.width() > 0 && points.height() > 0
                    && isFinite(points.width()) && isFinite(points.height())) {
                    const double worldScale = 1000.0 / points.width();
                    const QSizeF world = points * worldScale;
                    QImage image;
                    if (i < kEagerPreviewPages) {
                        const double rasterScale = std::min(
                            0.75 * worldScale,
                            700.0 / std::max(points.width(), points.height()));
                        if (isFinite(rasterScale) && rasterScale > 0.0) {
                            const QSize raster(std::max(1, int(std::ceil(points.width() * rasterScale))),
                                               std::max(1, int(std::ceil(points.height() * rasterScale))));
                            QImage rendered = doc.render(i, raster);
                            if (!rendered.isNull()) {
                                image = QImage(rendered.size(), QImage::Format_ARGB32_Premultiplied);
                                image.fill(Qt::white);
                                QPainter bg(&image);
                                bg.drawImage(0, 0, rendered);
                            }
                        }
                    }
                    ImageItem page;
                    page.id = freshId();
                    page.rect = QRectF(-world.width() / 2.0, -world.height() / 2.0,
                                       world.width(), world.height());
                    page.image = image;
                    page.isPdfPage = true;
                    page.pdfPageIndex = i;
                    page.pdfSourcePath = absPdfPath;
                    pages.append(page);
                }
                const int done = i + 1;
                if (done == total || (done % progressStep) == 0) {
                    postUi([selfGuard, phGuard, cancelToken, fileLabel, done, total] {
                        if (!selfGuard || cancelToken->load())
                            return;
                        if (phGuard)
                            phGuard->setStatus(QStringLiteral("%1 de %2").arg(done).arg(total));
                        if (selfGuard->m_toast) {
                            selfGuard->m_toast->showProgress(QStringLiteral("Importando «%1»").arg(fileLabel),
                                done, total, [cancelToken] { cancelToken->store(true); });
                        }
                    });
                }
            }

            if (cancelToken->load() || !alive->load() || pages.isEmpty()) {
                postUi([selfGuard, phGuard, cancelToken] {
                    if (!selfGuard)
                        return;
                    if (phGuard) {
                        selfGuard->m_importingCards.removeOne(phGuard.data());
                        phGuard->deleteLater();
                    }
                    if (selfGuard->m_toast)
                        selfGuard->m_toast->showMessage(
                            cancelToken->load() ? QStringLiteral("Importación cancelada")
                                                : QStringLiteral("No se pudo importar el PDF (archivo protegido o dañado)"),
                            {}, {}, QStringLiteral("pdf"));
                    selfGuard->updateHeaderAndEmptyState();
                    selfGuard->relayoutGrid();
                });
                return;
            }

            QDir().mkpath(targetDir);
            const QString nbPath = LibraryStore::uniqueNotebookPath(targetDir, safeBase);
            NotebookDocument nbDoc;
            nbDoc.configureBlank(ThemeId::PaperLight, BackgroundTemplate::Blank, PageFormat::Infinite,
                                 1.0, CoverStyle{});
            nbDoc.insertPdfPages(pages, true);
            const bool saved = nbDoc.saveToFile(nbPath, NotebookDocument::DocumentToolSettings{}, true);

            postUi([selfGuard, phGuard, saved, nbPath, safeBase, tagIds] {
                if (!selfGuard)
                    return;
                if (phGuard) {
                    selfGuard->m_importingCards.removeOne(phGuard.data());
                    phGuard->deleteLater();
                }
                if (!saved) {
                    if (selfGuard->m_toast)
                        selfGuard->m_toast->showMessage(QStringLiteral("No se pudo guardar el PDF importado"),
                                                        {}, {}, QStringLiteral("alert"));
                    selfGuard->updateHeaderAndEmptyState();
                    selfGuard->relayoutGrid();
                    return;
                }
                for (const QString& tid : tagIds)
                    LibraryStore::setDocumentTag(nbPath, tid, true);
                selfGuard->refreshLibrary();
                if (selfGuard->m_toast) {
                    selfGuard->m_toast->showMessage(
                        QStringLiteral("«%1» importado").arg(safeBase),
                        QStringLiteral("Abrir"),
                        [selfGuard, nbPath] {
                            if (selfGuard)
                                emit selfGuard->openNotebookRequested(nbPath);
                        },
                        QStringLiteral("pdf"));
                }
            });
        });
}

#ifdef Q_OS_ANDROID
void HomeScreen::recoverNotebooks() {
    android::recoverLibrary(LibraryStore::resolveDirectory({}), [self = QPointer(this)](const android::Recovery& r) {
        if (!self)
            return;
        if (r.phase == android::Recovery::Started) {
            self->showInfoToast(QStringLiteral("Recuperando tus cuadernos"), QStringLiteral("restore"));
            return;
        }
        if (r.phase == android::Recovery::WrongFolder) {
            self->showErrorToast(QStringLiteral("Elige la carpeta Finily, dentro de Documentos"));
            return;
        }
        LibraryStore::invalidateCache();
        self->refreshLibrary();
        if (r.failed > 0)
            self->showErrorToast(QStringLiteral("Recuperados: %1. Con problemas: %2").arg(r.notebooks).arg(r.failed));
        else
            self->showInfoToast(r.notebooks == 0   ? QStringLiteral("No hay cuadernos por recuperar")
                                : r.notebooks == 1 ? QStringLiteral("1 cuaderno recuperado")
                                                   : QStringLiteral("%1 cuadernos recuperados").arg(r.notebooks));
    });
}
#endif

void HomeScreen::importExternalImageFile(const QString& imgPath, const QString& folderRelativePath) {
    QImage img(imgPath);
    if (img.isNull()) {
        showError(QStringLiteral("No se pudo leer la imagen."));
        return;
    }
    const QString base = LibraryStore::sanitizeBaseName(QFileInfo(imgPath).completeBaseName());
    const QString safeBase = base.isEmpty() ? QStringLiteral("Imagen") : base;
    const QString targetDir = LibraryStore::resolveDirectory(folderRelativePath);
    if (targetDir.isEmpty())
        return;
    QDir().mkpath(targetDir);
    const QString nbPath = LibraryStore::uniqueNotebookPath(targetDir, safeBase);

    const double maxDim = 960.0;
    const double scale = std::min(1.0, maxDim / std::max(1, std::max(img.width(), img.height())));
    const QSizeF worldSize(img.width() * scale, img.height() * scale);

    PageData page;
    ImageItem item;
    item.id = freshId();
    item.image = img;
    item.rect = QRectF(-worldSize.width() / 2.0, -worldSize.height() / 2.0,
                       worldSize.width(), worldSize.height());
    page.images.append(item);

    const auto settings = documentSettings(ShapeKind::Triangle, true, true, false,
                                           PressureProfile::Light, ThemeId::PaperLight,
                                           BackgroundTemplate::Blank, Viewport{}, PageFormat::Infinite);
    if (!serializeDocumentToFile(nbPath, {page}, 0, settings, true)) {
        showError(QStringLiteral("No se pudo guardar la imagen importada."));
        return;
    }
    updateCoverThumbnailForPages(nbPath, {page}, ThemeId::PaperLight, BackgroundTemplate::Blank,
                                 PageFormat::Infinite, 1.0);
    refreshLibrary();
    if (m_toast) {
        m_toast->showMessage(QStringLiteral("«%1» importado").arg(safeBase),
                             QStringLiteral("Abrir"),
                             [this, nbPath] { emit openNotebookRequested(nbPath); },
                             QStringLiteral("docs"));
    }
}

void HomeScreen::showError(const QString& text) {
    if (m_toast)
        m_toast->showMessage(text, {}, {}, QStringLiteral("alert"));
}

ObjectCard* HomeScreen::hoveredCard() const {
    for (FolderCard* fc : m_folderCards)
        if (fc && fc->isVisible() && fc->underMouse())
            return fc;
    for (NotebookCard* c : m_cards)
        if (c && c->isVisible() && c->underMouse())
            return c;
    return nullptr;
}

NotebookCard* HomeScreen::notebookCardFor(const QString& filePath) const {
    for (NotebookCard* nc : m_cards)
        if (nc && nc->filePath() == filePath)
            return nc;
    return nullptr;
}

} // namespace finily
