#include "ui/ToolShortcuts.h"
#include "ui/FloatingToolbar.h"
#include "ui/Notices.h"
#include "ui/FileDialogs.h"

#include "core/Utils.h"
#include "engine/LibraryStore.h"
#include "ui/CanvasWidget.h"
#include "ui/editor/EditorChrome.h"
#include "ui/editor/EditorExportSheet.h"
#include "ui/editor/EditorSidePanels.h"
#include "ui/home/HomeMenu.h"
#include "ui/home/HomeTheme.h"
#include "ui/home/NewBoardSheet.h"
#include "ui/home/NewNotebookSheet.h"

#include <QFileInfo>
#include <QFontMetricsF>
#include <QStringList>

#include <algorithm>

namespace finily {

void FloatingToolbar::showToast(const QString& message, bool withUndo) {
    if (!m_toast)
        return;
    m_toast->showMessage(message, withUndo ? tr("Deshacer") : QString(), [this] {
        m_canvas->undo();
        refreshFromCanvas();
    });
}

void FloatingToolbar::showNewTabMenu(const QRect& anchorRect, bool canCreate) {
    openDocPicker(anchorRect, tr("Abrir otro"), {}, m_canvas ? m_canvas->currentFilePath() : QString(),
                  [this](const QString& path) { emit openNotebookInNewTabRequested(path); }, canCreate);
}

void FloatingToolbar::showTabMenu(int index, const QPoint& globalPos) {
    // Solo lo que no tiene otra puerta: renombrar es doble clic, y Exportar ya guarda una copia en Finily.
    closeTransientPopovers();
    m_dropdownMenu->openMenu({{1, QStringLiteral("Cerrar pestaña"), shortcuts::kKeyboard ? QStringLiteral("Ctrl+W") : QString(), QStringLiteral("x"), QStringLiteral("ui")}},
                             QRect(mapFromGlobal(globalPos), QSize(1, 1)), size(), [this, index](int) {
        updateOverlayMask();
        emit closeTabRequested(index);
    });
    updateOverlayMask();
}

// Lo que se puede hacer con lo elegido o, sobre la hoja vacía, con la hoja.
void FloatingToolbar::showSheetMenu(const QPoint& globalPos, const QPointF& world) {
    closeTransientPopovers();
    const auto act = [this](const QString& icon, const QString& pack, const QString& label,
                            std::function<void()> fn, const QString& shortcut = {}, bool enabled = true) {
        HomeMenuItem item = HomeMenuItem::act(icon, label, [this, fn = std::move(fn)] {
            fn();
            refreshFromCanvas();
        }, shortcut);
        item.pack = pack;
        item.enabled = enabled;
        return item;
    };
    const QString ui = QStringLiteral("ui"), ed = QStringLiteral("editor");
    CanvasWidget* const c = m_canvas;
    QVector<HomeMenuItem> items;
    if (c->hasSelection()) {
        const bool locked = c->isSelectionLocked();
        const bool canFlip = c->hasAnySelectedShape() || c->hasSelectedStrokes() || c->hasAnySelectedImage();
        items.append(HomeMenuItem::row(HomeMenuItem::Kind::Tiles, {}, {
            act(QStringLiteral("cut"), ed, tr("Cortar"), [c] { c->cutSelection(); }, {}, !locked),
            act(QStringLiteral("copy"), ui, tr("Copiar"), [c] { c->copySelection(); }),
            act(QStringLiteral("pages"), ui, tr("Duplicar"), [c] { c->duplicateSelection(); }),
        }));
        items.append(HomeMenuItem::sep());
        if (canFlip) // un texto no se voltea
            items.append(HomeMenuItem::row(HomeMenuItem::Kind::Pair, tr("Voltear"), {
                act(QStringLiteral("flip-h"), ed, tr("Horizontal"), [c] { c->flipSelectionHorizontal(); }, {}, !locked),
                act(QStringLiteral("flip-v"), ed, tr("Vertical"), [c] { c->flipSelectionVertical(); }, {}, !locked),
            }));
        items.append(HomeMenuItem::row(HomeMenuItem::Kind::Pair, tr("Orden"), {
            act(QStringLiteral("front"), ed, tr("Traer al frente"), [c] { c->bringSelectionToFront(); }, {}, !locked),
            act(QStringLiteral("back"), ed, tr("Enviar al fondo"), [c] { c->sendSelectionToBack(); }, {}, !locked),
        }));
        QVector<HomeMenuItem> more;
        if (c->canGroupSelection())
            more.append(act(QStringLiteral("group"), ed, tr("Agrupar"), [c] { c->groupSelection(); }, QStringLiteral("Ctrl G")));
        else if (c->canUngroupSelection())
            more.append(act(QStringLiteral("group"), ed, tr("Desagrupar"), [c] { c->ungroupSelection(); }));
        if (!locked && !tabletUi())
            more.append(act(QStringLiteral("clock"), ui, c->selectionHasStep() ? tr("Mostrar siempre") : tr("Mostrar después"),
                            [this, c] {
                                QMetaObject::invokeMethod(this, [this] { setStepsPanelOpen(true); }, Qt::QueuedConnection);
                                c->toggleSelectionStep();
                            }));
        if (c->hasLockableSelection())
            more.append(act(locked ? QStringLiteral("unlock") : QStringLiteral("lock"), ed,
                            locked ? tr("Desbloquear") : tr("Bloquear"), [c] { c->toggleLockSelection(); }));
        if (c->canSendCropToOtherSide() && !locked)
            more.append(act(QStringLiteral("send-page"), ed, tr("Pasar al otro lado"),
                            [this] { emit selectionToOtherSideRequested(); }));
        if (!more.isEmpty())
            items << HomeMenuItem::sep() << more;
    } else {
        items = {
            act(QStringLiteral("paste"), ed, tr("Pegar"), [c, world] { c->pasteFromClipboard(world); },
                QStringLiteral("Ctrl V"), CanvasWidget::canPaste()),
            act(QStringLiteral("img"), ui, tr("Agregar una imagen"), [this] { insertImageDialog(); }),
        };
    }
    m_sheetMenu->popup(mapFromGlobal(globalPos) + QPoint(2, -16), items);
}

void FloatingToolbar::insertImageDialog() {
    if (!m_canvas)
        return;
    closeTransientPopovers();
    const QString path = files::open(
        window(), tr("Insertar imagen"), QString(),
        tr("Imágenes (*.png *.jpg *.jpeg *.webp *.bmp *.svg)"));
    if (path.isEmpty())
        return;
    if (m_canvas->importImageFile(path)) {
        QStringList recents = readAppSetting(QStringLiteral("editor/recentImages")).toStringList();
        recents.removeAll(path);
        recents.prepend(path);
        while (recents.size() > 16)
            recents.removeLast();
        writeAppSetting(QStringLiteral("editor/recentImages"), recents);
        if (m_elementsPanel && m_elementsPanel->isVisible())
            m_elementsPanel->syncFromCanvas();
    }
    refreshFromCanvas();
}

void FloatingToolbar::importPdfDialog() {
    if (!m_canvas)
        return;
    closeTransientPopovers();
    const QString path =
        files::open(window(), tr("Importar PDF"), QString(), tr("Archivos PDF (*.pdf)"));
    if (path.isEmpty())
        return;
    m_canvas->importPdfFile(path);
    refreshFromCanvas();
}

void FloatingToolbar::exportPdfDialog() {
    if (!m_canvas)
        return;
    closeTransientPopovers();
    m_exportSheet->setOpenPaths(m_openTabPaths);
    m_exportSheet->setGeometry(rect());
    m_exportSheet->openExport();
    updateOverlayMask();
}

void FloatingToolbar::newDocumentAction() {
    if (!m_canvas)
        return;
    closeTransientPopovers();
    if (!confirmDiscardChanges(QStringLiteral("crear un cuaderno nuevo")))
        return;
    m_canvas->newDocument();
    refreshFromCanvas();
}

void FloatingToolbar::openNotebookDialog() {
    if (!m_canvas)
        return;
    closeTransientPopovers();
    if (!confirmDiscardChanges(QStringLiteral("abrir otro cuaderno")))
        return;
    const QString path = files::open(window(), tr("Abrir cuaderno"), QString(),
                                                      tr("Cuaderno Finily (*.finily)"));
    if (path.isEmpty())
        return;
    if (!m_canvas->loadFromFile(path))
        showToast(tr("No se pudo abrir el cuaderno"));
    refreshFromCanvas();
}

bool FloatingToolbar::confirmDiscardChanges(const QString& action) {
    if (!m_canvas || !m_canvas->hasUnsavedChanges())
        return true;
    const auto choice = m_confirm->exec(tr("Cambios sin guardar"), tr("¿Quieres guardarlos antes de %1?").arg(action),
                                        tr("Guardar"), false, tr("Descartar"));
    if (choice == ConfirmDialog::Confirmed) {
        saveNotebookAction();
        m_canvas->waitForAutosave(); // aquí sí hay que saber si llegó al disco
        return !m_canvas->hasUnsavedChanges();
    }
    return choice == ConfirmDialog::Alternative;
}

void FloatingToolbar::saveNotebookAction() {
    if (!m_canvas)
        return;
    closeTransientPopovers();
    const QString current = m_canvas->currentFilePath();
    if (current.isEmpty()) {
        saveNotebookAsDialog();
        return;
    }
    m_canvas->saveInBackground(); // el lienzo avisa cuando está en disco, o si falla
    refreshFromCanvas();
}

void FloatingToolbar::saveNotebookAsDialog() {
    if (!m_canvas)
        return;
    closeTransientPopovers();
    QString path = files::save(window(), tr("Guardar cuaderno"),
                                                QStringLiteral("cuaderno.finily"),
                                                tr("Cuaderno Finily (*.finily)"), false);
    if (path.isEmpty())
        return;
    if (!path.endsWith(QStringLiteral(".finily"), Qt::CaseInsensitive))
        path += QStringLiteral(".finily");
    const bool exists = QFileInfo::exists(path);
    if (exists && m_confirm->exec(tr("¿Reemplazar «%1»?").arg(QFileInfo(path).fileName()),
                                  tr("Se perderá el archivo anterior."), tr("Reemplazar"), true) != ConfirmDialog::Confirmed)
        return;
    if (m_canvas->saveToFile(path, !exists))
        showToast(files::savedNotice(tr("Copia guardada")));
    refreshFromCanvas();
}

} // namespace finily
