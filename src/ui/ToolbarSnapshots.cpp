#ifdef FINILY_DEV_SNAPSHOTS

#include "ui/FloatingToolbar.h"

#include "core/Utils.h"
#include "ui/CanvasWidget.h"
#include "ui/PointerLibrary.h"
#include "ui/ToolShortcuts.h"
#include "ui/editor/EditorChrome.h"
#include "ui/editor/EditorColorPopover.h"
#include "ui/editor/EditorExportSheet.h"
#include "ui/editor/EditorModals.h"
#include "ui/editor/EditorOptionsBar.h"
#include "ui/editor/EditorPagesViewer.h"
#include "ui/editor/EditorSidePanels.h"
#include "ui/editor/EditorToolPanels.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QTimer>

#include <algorithm>

namespace finily {

// Toca cada opción de Ajustes y de Exportar y mira si cambió de verdad lo que dice.
void FloatingToolbar::probeSheets() {
    QFile log(qEnvironmentVariable("FINILY_SNAPSHOT_LOG"));
    if (!log.open(QIODevice::WriteOnly) || !m_canvas)
        return;
    const auto check = [&log](const QString& what, bool ok) {
        log.write((ok ? QStringLiteral("bien  ") : QStringLiteral("MAL   ")).toUtf8() + what.toUtf8() + '\n');
    };
    const auto tap = [](QWidget* w, const QPointF& pos) {
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent ev(type, pos, w->mapToGlobal(pos), Qt::LeftButton,
                           type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(w, &ev);
        }
    };
    auto* form = m_settingsModal->findChild<EditorForm*>();
    const auto row = [&](EditorForm* f, const char* id, qreal fromRight = 40.0) {
        QRectF r = f->rowRect(QString::fromLatin1(id));
        f->scrollTo(r.center().y() - f->height() * 0.5, false);
        r.translate(0.0, -f->offset());
        tap(f, QPointF(r.right() - fromRight, r.center().y()));
    };
    const auto flips = [&](const char* id, const std::function<bool()>& state) {
        const bool before = state();
        row(form, id);
        const bool once = state() != before;
        row(form, id);
        check(QStringLiteral("interruptor %1").arg(QString::fromLatin1(id)), once && state() == before);
    };

    openSettingsModal(QStringLiteral("guias"));
    flips("hold", [this] { return m_canvas->holdToShapeEnabled(); });

    m_settingsModal->openSection(QStringLiteral("lapiz"));
    m_settingsModal->pressedButton(QStringLiteral("eraserTip"));
    flips("eraserTip", [this] { return m_canvas->stylusEraserTipEnabled(); });
    m_settingsModal->pressedButton(QStringLiteral("upper"));
    m_settingsModal->pressedButton(QStringLiteral("pad2"));
    check("los botones apretados salen", !form->rowRect(QStringLiteral("action/upper")).isEmpty() && !form->rowRect(QStringLiteral("action/pad2")).isEmpty());
    row(form, "action/pad2");
    auto* menu = m_settingsModal->findChild<EditorDropdownMenu*>();
    check("la acción abre su menú", menu->isVisible());
    closeOpenModal();
    check("Escape cierra el menú y no Ajustes", m_settingsModal->isVisible() && !menu->isVisible());
    row(form, "action/pad2");
    QMouseEvent pick(QEvent::MouseButtonRelease, {60.0, 24.0}, menu->mapToGlobal(QPointF(60.0, 24.0)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(menu, &pick);
    check("botón de la tableta", padButtonAction(2) == TabletAction::Undo);
    m_settingsModal->openSection(QStringLiteral("puntero"));
    const QRectF tiles = form->rowRect(QStringLiteral("pointer"));
    tap(form, QPointF(tiles.left() + tiles.width() * 0.5, tiles.top() + 40.0));
    check("puntero de punto", m_canvas->cursorStyle() == int(PointerStyle::Dot));
    m_canvas->setCursorStyle(0);

    m_settingsModal->openSection(QStringLiteral("guias"));
    flips("guideOrtho", [this] { return m_canvas->smartGuideOptions().orthoPerpGuides; });
    flips("guideParallel", [this] { return m_canvas->smartGuideOptions().parallelGuides; });
    flips("guideAlign", [this] { return m_canvas->smartGuideOptions().alignXY; });
    flips("guidePoints", [this] { return m_canvas->smartGuideOptions().snapKeyPoints; });
    m_settingsModal->openSection(QStringLiteral("apariencia"));
    emit form->segmentPicked(QStringLiteral("openDocs"), 1);
    check("documentos abiertos: todos", m_openDocsMode == 1);
    emit form->segmentPicked(QStringLiteral("openDocs"), 0);
    check("documentos abiertos: solo el actual", m_openDocsMode == 0);
    m_settingsModal->openSection(QStringLiteral("atajos"));
    const auto press = [this](int key, const QString& text) {
        QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier, text);
        QCoreApplication::sendEvent(m_settingsModal, &down);
    };
    const QString penKey = shortcuts::toolKey(2);
    const QString eraserKey = shortcuts::toolKey(4);
    row(form, "key2");
    press(eraserKey.at(0).unicode(), eraserKey.toLower());
    check("cambiar la tecla del lápiz intercambia", shortcuts::toolKey(2) == eraserKey && shortcuts::toolKey(4) == penKey);
    row(form, "keysReset");
    check("volver a las teclas de siempre", shortcuts::allDefault());
    m_canvas->setTool(ToolType::Pen);
    m_settingsModal->closeSheet();
    m_canvas->setTool(ToolType::Hand);
    usePen(1);
    check("la tecla 2 pone el segundo lápiz, el bolígrafo", m_canvas->tool() == ToolType::Pen && m_canvas->penTip() == int(PenTip::Ballpoint));

    exportPdfDialog();
    form = m_exportSheet->findChild<EditorForm*>();
    const int all = m_exportSheet->pagesToExport();
    check("exportar todas", all == m_canvas->pageCount());
    m_exportSheet->choose(EditorExportSheet::Pdf, EditorExportSheet::Current, true, true);
    check("exportar solo esta", m_exportSheet->pagesToExport() == 1);
    m_exportSheet->choose(EditorExportSheet::Pdf, EditorExportSheet::Marked, true, true);
    int marked = 0;
    for (int i = 0; i < m_canvas->pageCount(); ++i)
        marked += m_canvas->pageMarked(i);
    check("exportar solo las marcadas", m_exportSheet->pagesToExport() == (marked ? marked : all));
    check("no pisa el cuaderno abierto", !m_exportSheet->exportTo(m_canvas->currentFilePath()));
    check("con la hoja abierta no actúan los atajos", hasModalOpen());
    closeOpenModal();
    check("Escape la cierra", !m_exportSheet->isVisible() && !hasModalOpen());
}

void FloatingToolbar::applySnapshotScene(const QString& scene) {
    if (scene == QLatin1String("premium-left") || scene == QLatin1String("premium-bottom")) {
        const bool bottom = scene == QLatin1String("premium-bottom");
        setDockMode(bottom ? ToolbarDockMode::Float : ToolbarDockMode::Top);
        m_optionsMode = bottom ? ToolbarDockMode::Float : ToolbarDockMode::Left;
        selectTool(bottom ? ToolType::Shape : ToolType::Eraser);
        if (bottom)
            m_canvas->setShapeKind(ShapeKind::Triangle);
        else
            m_canvas->setEraserMode(EraserMode::Area);
    } else if (scene == QLatin1String("left")) {
        setDockMode(ToolbarDockMode::Left);
    } else if (scene == QLatin1String("float")) {
        setDockMode(ToolbarDockMode::Float);
    } else if (scene == QLatin1String("switch")) {
        selectTool(ToolType::Pen);
        const ToolType order[] = {ToolType::Hand, ToolType::Shape, ToolType::Eraser, ToolType::Pen};
        for (int i = 0; i < 4; ++i)
            QTimer::singleShot(500 + i * 500, this, [this, t = order[i]] { selectTool(t); });
    } else if (scene == QLatin1String("sel") || scene == QLatin1String("lasso-bar") || scene == QLatin1String("eraser-bar")) {
        selectTool(scene == QLatin1String("sel") ? ToolType::Select
                   : scene == QLatin1String("lasso-bar") ? ToolType::Lasso : ToolType::Eraser);
    } else if (scene == QLatin1String("pen") || scene == QLatin1String("hl") || scene == QLatin1String("eraser")
               || scene == QLatin1String("fill") || scene == QLatin1String("lasso") || scene == QLatin1String("text")
               || scene == QLatin1String("shapes")) {
        const ToolType t = scene == QLatin1String("pen") ? ToolType::Pen
            : scene == QLatin1String("hl") ? ToolType::Highlighter
            : scene == QLatin1String("eraser") ? ToolType::Eraser
            : scene == QLatin1String("fill") ? ToolType::Fill
            : scene == QLatin1String("lasso") ? ToolType::Lasso
            : scene == QLatin1String("text") ? ToolType::Text : ToolType::Shape;
        selectTool(t);
        openToolPanel(t, m_optionsBar->geometry());
    } else if (scene.startsWith(QLatin1String("color"))) {
        selectTool(ToolType::Pen);
        openColorPopover(ToolType::Pen, m_optionsBar->colorRect());
        if (auto* seg = m_colorPopover->findChild<EditorSegControl*>(); seg && scene.size() > 5) {
            seg->setCurrentIndex(scene.mid(5).toInt());
            emit seg->currentIndexChanged(seg->currentIndex());
        }
    } else if (scene == QLatin1String("width")) {
        selectTool(ToolType::Pen);
        openColorPopover(ToolType::Pen, m_optionsBar->colorRect());
    } else if (scene == QLatin1String("paper")) {
        openPaperPanel(m_topBar->paperButtonRect());
    } else if (scene == QLatin1String("titlemenu")) {
        openDocsPopover(m_topBar->titleButtonRect());
    } else if (scene.startsWith(QLatin1String("elements"))) {
        // «elements/Geometría» abre esa carpeta; «:texto» busca; «:elegir», «:mover» y «:carpeta» muestran esos modos
        openElements();
        const QString extra = scene.section(QLatin1Char(':'), 1), folder = scene.section(QLatin1Char(':'), 0, 0).mid(8);
        m_elementsPanel->openFolder(elements::root() + folder);
        if (extra == QLatin1String("elegir"))
            m_elementsPanel->startPicking(elements::list(m_elementsPanel->folder()).items.mid(0, 2));
        else if (extra == QLatin1String("mover"))
            m_elementsPanel->startMove({elements::cover(elements::root())});
        else if (extra == QLatin1String("carpeta"))
            m_elementsPanel->startNaming({});
        else if (!extra.isEmpty())
            m_elementsPanel->search(extra);
    } else if (scene == QLatin1String("right-pen") || scene == QLatin1String("float-pen")) {
        setDockMode(scene == QLatin1String("right-pen") ? ToolbarDockMode::Right : ToolbarDockMode::Float);
        openColorPopover(ToolType::Pen, m_optionsBar->colorRect());
    } else if (scene.startsWith(QLatin1String("paginas"))) {
        // paginas0/1/2 (todas, marcadas, índice); «:elegir», «:arrastrar», «:toques» o «:medir»
        const QString extra = scene.section(QLatin1Char(':'), 1);
        const bool many = extra == QLatin1String("medir500");
        if (many) {
            QVector<PageData> more;
            for (int i = m_canvas->pageCount(); i < 500; ++i)
                more.append(*m_canvas->pageDataAt(i % m_canvas->pageCount()));
            for (int i = 0; i < more.size(); ++i)
                if (!more.at(i).images.isEmpty())
                    more[i].images[0].id = freshId(); // que ninguna comparta miniatura
            m_canvas->insertPages(m_canvas->pageCount(), more);
        }
        openPagesViewer();
        m_pagesViewer->setFilter(scene.mid(7, 1).toInt());
        if (extra == QLatin1String("elegir")) {
            m_pagesViewer->selectForSnapshot({2, 7});
        } else if (extra == QLatin1String("arrastrar") || extra == QLatin1String("soltar")) {
            QTimer::singleShot(300, this, [this, extra] {
                m_pagesViewer->dragForSnapshot(1, 7, extra == QLatin1String("soltar"));
            });
        } else if (extra == QLatin1String("toques") || extra.startsWith(QLatin1String("medir"))) {
            QTimer::singleShot(200, this, [this, extra] {
                QStringList lines;
                if (extra == QLatin1String("toques"))
                    m_pagesViewer->probe(lines);
                else
                    m_pagesViewer->measure(lines);
                QFile log(qEnvironmentVariable("FINILY_SNAPSHOT_LOG"));
                if (log.open(QIODevice::WriteOnly))
                    log.write(lines.join(QLatin1Char('\n')).toUtf8() + '\n');
            });
        }
    } else if (scene == QLatin1String("left-width") || scene == QLatin1String("left-elements")) {
        setDockMode(ToolbarDockMode::Left);
        if (scene == QLatin1String("left-width"))
            openColorPopover(ToolType::Pen, m_optionsBar->colorRect());
        else
            openElements();
    } else if (scene == QLatin1String("carga")) {
        // Recorre toda la lista de pegatinas cuadro a cuadro y anota tiempos y memoria.
        openElements();
        m_elementsPanel->openFolder(elements::root() + QStringLiteral("/Jardín"));
        EditorScrollView* view = nullptr;
        for (auto* list : m_elementsPanel->findChildren<EditorScrollView*>())
            if (list->isVisible())
                view = list;
        const auto rssKb = [] {
            QFile f(QStringLiteral("/proc/self/statm"));
            return f.open(QIODevice::ReadOnly) ? f.readAll().split(' ').value(1).toLongLong() * 4 : 0;
        };
        QTimer::singleShot(300, this, [this, view, rssKb] {
            QFile log(qEnvironmentVariable("FINILY_SNAPSHOT_LOG"));
            if (!view || !log.open(QIODevice::WriteOnly))
                return;
            const qint64 before = rssKb();
            double total = 0.0, worst = 0.0;
            int n = 0;
            for (qreal y = 0.0; y < view->contentHeight(); y += 30.0, ++n) {
                QElapsedTimer t;
                t.start();
                view->scrollTo(y, false);
                QApplication::processEvents(); // pinta y crea las miniaturas que tocan
                const double ms = t.nsecsElapsed() / 1e6;
                total += ms;
                worst = std::max(worst, ms);
            }
            log.write(QStringLiteral("alto %1 px, %2 cuadros, media %3 ms, peor %4 ms, memoria %5 -> %6 MB\n")
                          .arg(view->contentHeight()).arg(n).arg(total / std::max(1, n), 0, 'f', 2).arg(worst, 0, 'f', 1)
                          .arg(before / 1024).arg(rssKb() / 1024).toUtf8());
        });
    } else if (scene == QLatin1String("hojas")) {
        probeSheets();
    } else if (scene.startsWith(QLatin1String("ajustes"))) {
        openSettingsModal(scene.section(QLatin1Char(':'), 1)); // ajustes:lapiz, ajustes:atajos…
    } else if (scene.startsWith(QLatin1String("exportar"))) {
        // exportar:formato,páginas,cuadrícula,apuntes  (0/1/2, 0/1/2, 0/1, 0/1)
        const QStringList o = scene.section(QLatin1Char(':'), 1).split(QLatin1Char(','));
        exportPdfDialog();
        if (o.size() == 4)
            m_exportSheet->choose(EditorExportSheet::Format(o.at(0).toInt()), EditorExportSheet::Range(o.at(1).toInt()),
                                  o.at(2) == QLatin1String("1"), o.at(3) == QLatin1String("1"));
        const QString out = qEnvironmentVariable("FINILY_SNAPSHOT_EXPORT");
        if (!out.isEmpty())
            m_exportSheet->exportTo(out);
    }
}

} // namespace finily

#endif
