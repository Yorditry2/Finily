#include "ui/editor/EditorExportSheet.h"
#include "ui/FileDialogs.h"

#include "core/Utils.h"
#include "engine/PageTemplates.h"
#include "engine/NotebookDocument.h"
#include "engine/PdfEngine.h"
#include "ui/CanvasWidget.h"
#include "ui/home/HomeTheme.h"

#include <QDir>
#include <QFileInfo>
#include <QPainter>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

namespace finily {

// Montón de hojas en abanico con lo que se va a guardar.
class ExportStack : public QWidget {
public:
    explicit ExportStack(QWidget* parent) : QWidget(parent), m_thumbs(this) {
        m_thumbs.setBudgetKb(16 * 1024);
        connect(&m_thumbs, &PageThumbs::ready, this, [this] { update(); });
    }

    struct Sheet {
        QByteArray key;
        PageData page;
        double ar = 1.0;
    };

    void setSheets(const QVector<Sheet>& sheets, const PageLook& look, const QString& caption, bool dark) {
        m_sheets = sheets;
        m_look = look;
        m_caption = caption;
        m_dark = dark;
        m_pal = editorPaletteFor(dark);
        update();
    }
    void release() {
        m_sheets.clear();
        m_thumbs.clear();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const int n = int(m_sheets.size());
        for (int i = 0; i < n; ++i) {
            const Sheet& s = m_sheets.at(i);
            const QSizeF fit = QSizeF(s.ar, 1.0).scaled(QSizeF(width() * (n > 1 ? 0.74 : 0.88), height() * (n > 1 ? 0.7 : 0.88)),
                                                        Qt::KeepAspectRatio);
            const QSize px = (fit * devicePixelRatioF()).toSize();
            const qreal k = i - (n - 1) * 0.5;
            const QRectF r(-fit.width() * 0.5, -fit.height() * 0.5, fit.width(), fit.height());
            p.save();
            p.translate(width() * 0.5 + k * 16.0, height() * 0.5 + std::abs(k) * 8.0);
            p.rotate(k * 5.0);
            if (const QPixmap* pm = m_thumbs.get(s.key)) {
                p.drawPixmap(r, *pm, QRectF(pm->rect()));
            } else {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.fill2);
                p.drawRoundedRect(r, 12.0, 12.0);
                if (m_thumbs.idle())
                    m_thumbs.render(s.key, s.page, m_look, px, 12.0 * devicePixelRatioF());
            }
            p.setPen(QPen(m_dark ? QColor(255, 255, 255, 46) : QColor(0, 0, 0, 40), 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r, 12.0, 12.0);
            p.restore();
        }
        p.setFont(editorFont(n ? 14.0 : 15.5, QFont::Medium));
        p.setPen(m_pal.text2);
        p.drawText(n ? QRectF(0, height() - 52.0, width(), 24.0) : QRectF(rect()), Qt::AlignCenter, m_caption);
    }

private:
    PageThumbs m_thumbs;
    QVector<Sheet> m_sheets;
    PageLook m_look;
    QString m_caption;
    EditorPalette m_pal;
    bool m_dark = false;
};

// De una pizarra sin límites sale todo lo dibujado, aunque esté lejos. Devuelve la proporción de la imagen.
static double frameForImage(const CanvasWidget& canvas, int index, PageData& page) {
    QRectF used = isEndlessPage(canvas, index) ? contentBounds(page) : QRectF();
    if (used.isEmpty())
        return pageAspect(canvas, index);
    used.adjust(-28, -28, 28, 28);
    QRectF least(0, 0, 260, 195);
    least.moveCenter(used.center());
    page.notesSheetRect = used.united(least);
    return page.notesSheetRect.width() / page.notesSheetRect.height();
}

EditorExportSheet::EditorExportSheet(CanvasWidget* canvas, QWidget* parent)
    : EditorSheet(QSize(880, 620), QStringLiteral("Exportar"), QStringLiteral("Guardar"), true, parent),
      m_canvas(canvas) {
    m_pool.setMaxThreadCount(1);
    m_stack = new ExportStack(m_card);
    m_form = new EditorForm(m_card);
    connect(this, &EditorSheet::accepted, this, &EditorExportSheet::askWhere);
    connect(m_form, &EditorForm::segmentPicked, this, [this](const QString&, int i) {
        m_format = Format(i);
        rebuild();
    });
    connect(m_form, &EditorForm::tapped, this, [this] {
        m_range = Range((int(m_range) + 1) % 3);
        if (m_range == Marked && !hasMarkedPages())
            m_range = All;
        rebuild();
    });
    connect(m_form, &EditorForm::toggled, this, [this](const QString& id, bool on) {
        (id == QLatin1String("grid") ? m_grid : m_notes) = on;
        rebuild();
    });
}

EditorExportSheet::~EditorExportSheet() {
    m_pool.waitForDone(); // un archivo a medio escribir se termina antes de salir
}

void EditorExportSheet::openExport(Format format) {
    if (!m_canvas)
        return;
    m_canvas->setTool(m_canvas->tool()); // cierra el texto o la línea a medio hacer
    m_format = format;
    m_range = All;
    m_grid = m_notes = true;
    rebuild();
    openSheet();
}

void EditorExportSheet::choose(Format format, Range range, bool grid, bool notes) {
    m_format = format;
    m_range = range;
    m_grid = grid;
    m_notes = notes;
    rebuild();
}

void EditorExportSheet::hideEvent(QHideEvent* event) {
    EditorSheet::hideEvent(event);
    m_stack->release();
}

void EditorExportSheet::applyEditorTheme(bool dark) {
    EditorSheet::applyEditorTheme(dark);
    m_form->applyEditorTheme(dark);
    if (isVisible())
        rebuild();
}

void EditorExportSheet::layoutBody(const QRect& body) {
    const bool wide = body.width() >= 640;
    const int split = wide ? body.width() / 2 : 0;
    m_stack->setVisible(wide); // en una ventana muy estrecha mandan las opciones
    m_stack->setGeometry(22, body.top() + 4, std::max(10, split - 21), body.height() - 22);
    m_form->setGeometry(wide ? split + 23 : 22, body.top() + 6, body.width() - (wide ? split + 33 : 22), body.height() - 6);
}

bool EditorExportSheet::hasMarkedPages() const {
    for (int i = 0; i < m_canvas->pageCount(); ++i)
        if (m_canvas->pageMarked(i))
            return true;
    return false;
}

QVector<int> EditorExportSheet::chosenPages() const {
    QVector<int> out;
    if (!m_canvas)
        return out;
    for (int i = 0; i < m_canvas->pageCount(); ++i) {
        if (m_range == Current && i != m_canvas->currentPageIndex())
            continue;
        if (m_range == Marked && !m_canvas->pageMarked(i))
            continue;
        // Sin apuntes, de un PDF solo quedan sus hojas originales.
        if (!m_notes && m_format != Finily && !m_canvas->pdfPageRef(i).valid())
            continue;
        out.append(i);
    }
    return out;
}

QVector<PageData> EditorExportSheet::pagesData() const {
    QVector<PageData> out;
    const BackgroundTemplate tpl = pageLookOf(*m_canvas).tpl;
    for (int i : chosenPages()) {
        PageData page = *m_canvas->pageDataAt(i);
        if (m_format != Finily) {
            // Un horario o una lista son contenido de la hoja, no cuadrícula.
            if (!m_grid && !isPageTemplate(page.background.value_or(tpl)))
                page.background = BackgroundTemplate::Blank;
            if (!m_notes) {
                page.strokes.clear();
                page.shapes.clear();
                page.texts.clear();
                page.noteAnchors.clear();
                page.images.removeIf([](const ImageItem& image) { return !image.isPdfPage; });
            }
        }
        out.append(detachedPage(page));
    }
    return out;
}

void EditorExportSheet::rebuild() {
    if (!m_canvas)
        return;
    int marked = 0;
    int pdf = 0;
    bool anyGrid = false;
    const int count = m_canvas->pageCount();
    for (int i = 0; i < count; ++i) {
        marked += m_canvas->pageMarked(i);
        const bool isPdf = m_canvas->pdfPageRef(i).valid();
        pdf += isPdf;
        const auto tpl = m_canvas->pageDataAt(i)->background.value_or(m_canvas->defaultBackgroundTemplate());
        anyGrid = anyGrid || (!isPdf && tpl != BackgroundTemplate::Blank && !isPageTemplate(tpl));
    }
    if (m_range == Marked && marked == 0)
        m_range = All;

    using Row = EditorFormRow;
    QVector<Row> rows;
    Row format{Row::Segments, QStringLiteral("format")};
    format.options = {QStringLiteral("PDF"), QStringLiteral("Imagen"), QStringLiteral("Finily")};
    format.index = m_format;
    rows.append(format);
    rows.append(Row{Row::Gap});
    rows.append({Row::Info, QString(), QStringLiteral("Nombre"), baseName()});
    // Con varias hojas, cada toque pasa a la siguiente opción.
    Row range{count > 1 ? Row::Link : Row::Info, QStringLiteral("range"), QStringLiteral("Páginas")};
    range.value = count == 1 ? QStringLiteral("1")
                : m_range == All ? QStringLiteral("Todas, %1").arg(count)
                : m_range == Current ? QStringLiteral("Solo esta, la %1").arg(m_canvas->currentPageIndex() + 1)
                                     : QStringLiteral("Las marcadas, %1").arg(marked);
    rows.append(range);
    // Solo se ofrece lo que cambia algo en este documento.
    if (m_format != Finily && (anyGrid || pdf > 0)) {
        rows.append(Row{Row::Gap});
        if (anyGrid) {
            Row grid{Row::Switch, QStringLiteral("grid"), QStringLiteral("Incluir la cuadrícula")};
            grid.on = m_grid;
            rows.append(grid);
        }
        if (pdf > 0) {
            Row notes{Row::Switch, QStringLiteral("notes"), QStringLiteral("Incluir mis apuntes")};
            notes.on = m_notes;
            rows.append(notes);
        }
    }
    const QVector<int> pages = chosenPages();
    m_form->setRows(rows);
    m_actionBtn->setActive(!pages.isEmpty() && !m_busy);

    // La página abierta queda encima del montón, como en la mesa.
    QVector<int> shown = pages;
    if (shown.size() > 4) {
        const int here = int(std::max<qsizetype>(0, pages.indexOf(m_canvas->currentPageIndex())));
        const int first = std::clamp(here - 3, 0, int(pages.size()) - 4);
        shown = pages.mid(first, 4);
    }
    QVector<PageData> data = pagesData();
    QVector<ExportStack::Sheet> sheets;
    for (int i : std::as_const(shown)) {
        PageData& page = data[pages.indexOf(i)];
        const double aspect = frameForImage(*m_canvas, i, page);
        sheets.append({pageContentKey(page), page, aspect});
    }
    const int n = int(pages.size());
    m_stack->setSheets(sheets, pageLookOf(*m_canvas),
                       n == 0 ? QStringLiteral("No hay páginas que guardar")
                              : QString(),
                       m_dark);
}

QString EditorExportSheet::baseName() const {
    const QString name = m_canvas ? QFileInfo(m_canvas->currentFilePath()).completeBaseName() : QString();
    return name.isEmpty() ? QStringLiteral("Finily") : name;
}

void EditorExportSheet::askWhere() {
    const QVector<int> pages = chosenPages();
    if (pages.isEmpty() || m_busy)
        return;
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    const bool single = pages.size() == 1;
    const QString pageName = QStringLiteral("%1-pag-%2").arg(baseName()).arg(pages.first() + 1);
    QString path;
    if (m_format == Image && !single) {
        path = files::folder(window(), tr("Carpeta para las %1 imágenes").arg(pages.size()), dir);
    } else {
        const QString ext = m_format == Pdf ? QStringLiteral(".pdf")
                          : m_format == Image ? QStringLiteral(".png") : QStringLiteral(".finily");
        const QString filter = m_format == Pdf ? tr("Archivos PDF (*.pdf)")
                             : m_format == Image ? tr("Imagen PNG (*.png)") : tr("Cuaderno Finily (*.finily)");
        const QString suggested = (m_range == Current || m_format == Image) ? pageName
                                : m_format == Finily ? baseName() + QStringLiteral(" copia") : baseName();
        path = files::save(window(), tr("Exportar"), QDir(dir).filePath(suggested + ext), filter);
        if (!path.isEmpty() && !path.endsWith(ext, Qt::CaseInsensitive)) {
            path += ext;
            if (QFileInfo::exists(path)) { // el aviso de reemplazar fue para el nombre sin extensión
                emit message(tr("Ya existe «%1». Elige otro nombre.").arg(QFileInfo(path).fileName()));
                return;
            }
        }
    }
    if (!path.isEmpty() && exportTo(path))
        closeSheet();
}

bool EditorExportSheet::exportTo(const QString& path) {
    const QVector<int> numbers = chosenPages();
    if (!m_canvas || numbers.isEmpty() || path.isEmpty() || m_busy)
        return false;
    QStringList inUse = m_openPaths;
    inUse.append(QFileInfo(m_canvas->currentFilePath()).canonicalFilePath());
    const QString target = QFileInfo(path).canonicalFilePath();
    if (!target.isEmpty() && inUse.contains(target)) {
        emit message(tr("Ese cuaderno está abierto. Elige otro nombre."));
        return false;
    }

    QVector<PageData> pages = pagesData();
    const PageLook look = pageLookOf(*m_canvas);
    std::function<QString()> job; // devuelve el aviso final
    if (m_format == Pdf) {
        job = [path, pages, look] {
            const ThemeConfig theme = effectiveThemeConfig(look.theme, look.customBackground);
            return exportPagesToPdf(path, pages, theme, look.tpl, look.format, look.templateScale)
                ? files::savedNotice(tr("PDF guardado ✓")) : tr("No se pudo guardar el PDF");
        };
    } else if (m_format == Image) {
        QVector<double> aspects;
        for (int i : numbers)
            aspects.append(frameForImage(*m_canvas, i, pages[aspects.size()]));
        const bool single = numbers.size() == 1;
        job = [path, pages, look, numbers, aspects, single, base = baseName()] {
            for (int k = 0; k < pages.size(); ++k) {
                const QSize px = QSizeF(aspects.at(k), 1.0).scaled(3200.0, 3200.0, Qt::KeepAspectRatio).toSize();
                QString file = path;
                if (!single) { // en una carpeta no se pisa nada que ya estuviera
                    const QString name = QStringLiteral("%1-pag-%2").arg(base).arg(numbers.at(k) + 1);
                    file = QDir(path).filePath(name + QStringLiteral(".png"));
                    for (int copy = 2; QFileInfo::exists(file); ++copy)
                        file = QDir(path).filePath(QStringLiteral("%1 (%2).png").arg(name).arg(copy));
                }
                if (!renderPageImage(pages.at(k), look, px).save(file, "PNG"))
                    return tr("No se pudo guardar la página %1").arg(numbers.at(k) + 1);
            }
            return files::savedNotice(single ? tr("Imagen guardada ✓") : tr("%1 imágenes guardadas ✓").arg(pages.size()));
        };
    } else {
        NotebookSession session = m_canvas->exportSession();
        session.pages = pages;
        session.currentPageIndex = int(std::max<qsizetype>(0, numbers.indexOf(m_canvas->currentPageIndex())));
        session.filePath.clear();
        NotebookDocument::DocumentToolSettings tools;
        tools.shapeKind = m_canvas->shapeKind();
        tools.holdToShapeEnabled = m_canvas->holdToShapeEnabled();
        tools.smartGuidesEnabled = m_canvas->smartGuidesEnabled();
        tools.swapPenButtons = m_canvas->swapPenButtons();
        tools.pressureProfile = m_canvas->pressureProfile();
        tools.pressureCurve = m_canvas->pressureCurve();
        job = [path, session, tools] {
            NotebookDocument copy;
            copy.importSession(session);
            return copy.saveToFile(path, tools) ? tr("Copia guardada ✓") : tr("No se pudo guardar la copia");
        };
    }
    m_busy = true;
    emit message(numbers.size() > 1 ? tr("Guardando %1 páginas…").arg(numbers.size()) : tr("Guardando…"));
    m_pool.start([this, job = std::move(job)] {
        const QString text = job();
        // El destructor espera al hilo: `this` sigue vivo.
        QMetaObject::invokeMethod(this, [this, text] {
            m_busy = false;
            m_actionBtn->setActive(true);
            emit message(text);
        }, Qt::QueuedConnection);
    });
    return true;
}

} // namespace finily
