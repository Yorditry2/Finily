#include "ui/editor/EditorExportSheet.h"

#include "engine/Watermark.h"
#include "ui/FileDialogs.h"

#include "core/Utils.h"
#include "engine/PageTemplates.h"
#include "engine/NotebookDocument.h"
#include "engine/PdfEngine.h"
#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"
#include "ui/home/HomeTheme.h"

#include <QDate>
#include <QDir>
#include <QFileInfo>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QSet>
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

// Todas las páginas en miniatura para tocar las que se quieren. Solo se dibujan las que están a la vista.
class ExportPicker : public EditorScrollView {
public:
    explicit ExportPicker(QWidget* parent) : EditorScrollView(parent), m_thumbs(this) {
        m_thumbs.setBudgetKb(16 * 1024);
        connect(&m_thumbs, &PageThumbs::ready, this, qOverload<>(&QWidget::update));
    }

    std::function<void(int)> onToggled;

    void load(const CanvasWidget* canvas) {
        m_canvas = canvas;
        m_look = pageLookOf(*canvas);
        m_tallest = 0.0;
        for (int i = 0; i < canvas->pageCount() && m_tallest < 1.0; ++i)
            m_tallest = std::min(1.0, std::max(m_tallest, 1.0 / pageAspect(*canvas, i)));
        fit();
    }
    void setPicked(const QVector<int>& pages) {
        m_picked = QSet<int>(pages.cbegin(), pages.cend());
        update();
    }
    void reveal(int page) { scrollTo(cell(page).center().y() - height() * 0.5, false); }
    void release() { m_thumbs.clear(); }

protected:
    static constexpr int kCols = 3;
    static constexpr qreal kGap = 14.0, kLabel = 26.0;

    int count() const { return m_canvas ? m_canvas->pageCount() : 0; }
    QRectF cell(int i) const {
        const qreal w = (width() - 14.0 - (kCols - 1) * kGap) / kCols;
        const qreal h = w * m_tallest;
        return {2.0 + (i % kCols) * (w + kGap), 4.0 + (i / kCols) * (h + kLabel), w, h};
    }
    void fit() { setContentHeight(count() ? cell(count() - 1).bottom() + kLabel + 8.0 : 0.0); }
    void resizeEvent(QResizeEvent* e) override {
        EditorScrollView::resizeEvent(e);
        fit();
    }
    int itemAt(const QPointF& pos) const override {
        for (int i = 0; i < count(); ++i)
            if (cell(i).adjusted(-kGap / 2, 0.0, kGap / 2, kLabel - 2.0).contains(pos))
                return i;
        return -1;
    }
    void itemTapped(int i) override { onToggled(i); }

    void paintContent(QPainter& p, const QRectF& visible) override {
        for (int i = 0; i < count(); ++i) {
            const QRectF box = cell(i);
            if (!box.adjusted(0.0, -4.0, 0.0, kLabel).intersects(visible))
                continue;
            const PageData* page = m_canvas->pageDataAt(i);
            QSizeF fit = QSizeF(pageAspect(*m_canvas, i), 1.0).scaled(box.size(), Qt::KeepAspectRatio);
            QRectF r(QPointF(), fit);
            r.moveCenter(box.center());
            QPainterPath shape;
            shape.addRoundedRect(r, 7.0, 7.0);
            const QByteArray key = pageContentKey(*page);
            if (const QPixmap* thumb = m_thumbs.get(key)) {
                p.drawPixmap(r, *thumb, QRectF(thumb->rect()));
            } else {
                p.fillPath(shape, m_pal.fill1);
                if (m_thumbs.idle() && !m_thumbs.pending(key))
                    m_thumbs.render(key, *page, m_look, (fit * devicePixelRatioF()).toSize(), 7.0 * devicePixelRatioF());
            }
            const bool on = m_picked.contains(i);
            p.setBrush(Qt::NoBrush);
            p.setPen(on ? QPen(m_pal.selectionBlue, 2.5) : QPen(i == m_hover ? m_pal.text2 : m_pal.sep, 1.0));
            p.drawRoundedRect(on ? r.adjusted(-1.25, -1.25, 1.25, 1.25) : r, 8.0, 8.0);
            const QPointF badge = r.topRight() + QPointF(-11.0, 11.0);
            if (on) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.selectionBlue);
                p.drawEllipse(badge, 9.0, 9.0);
                paintUiIcon(&p, QRectF(badge - QPointF(6.0, 6.0), QSizeF(12.0, 12.0)), QStringLiteral("check"), Qt::white);
            }
            p.setFont(editorTabularFont(13.0, on ? QFont::DemiBold : QFont::Medium));
            p.setPen(on ? m_pal.selectionBlue : m_pal.text2);
            p.drawText(QRectF(box.left(), r.bottom() + 3.0, box.width(), 18.0), Qt::AlignCenter, QString::number(i + 1));
        }
    }

private:
    PageThumbs m_thumbs;
    PageLook m_look;
    QPointer<const CanvasWidget> m_canvas;
    qreal m_tallest = 1.0; // alto de la hoja más alta: así las filas quedan juntas
    QSet<int> m_picked;
};

// De una pizarra sin límites sale todo lo dibujado, aunque esté lejos. Devuelve la proporción de la imagen.
static double frameForImage(const CanvasWidget& canvas, int index, PageData& page) {
    if (isEndlessPage(canvas, index) && !page.notesSheetRect.isEmpty()) // ya encuadrada, con sus huecos
        return page.notesSheetRect.width() / page.notesSheetRect.height();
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
    m_picker = new ExportPicker(m_card);
    m_picker->onToggled = [this](int page) {
        if (!m_picked.removeOne(page))
            m_picked.insert(std::lower_bound(m_picked.begin(), m_picked.end(), page), page);
        m_pickedText = textFromPages(m_picked);
        if (QWidget* typing = m_form->focusWidget()) // lo tocado manda sobre lo que se estaba escribiendo
            typing->clearFocus();
        rebuild();
    };
    connect(m_form, &EditorForm::segmentPicked, this, &EditorExportSheet::onPicked);
    connect(m_form, &EditorForm::edited, this, &EditorExportSheet::onEdited);
    connect(m_form, &EditorForm::editDone, this, [this] {
        m_pickedText = textFromPages(m_picked);
        rebuild();
    });
    connect(m_form, &EditorForm::toggled, this, [this](const QString& id, bool on) {
        (id == QLatin1String("grid") ? m_grid : id == QLatin1String("split") ? m_split : m_notes) = on;
        rebuild();
    });
}

void EditorExportSheet::onPicked(const QString& id, int index) {
    if (id == QLatin1String("format")) {
        m_format = Format(index);
    } else if (id == QLatin1String("range")) {
        m_range = ranges().at(index);
        if (m_range == Custom && m_picked.isEmpty()) {
            m_picked = {m_canvas->currentPageIndex()};
            m_pickedText = textFromPages(m_picked);
        }
        rebuild();
        if (m_range == Custom)
            m_picker->reveal(m_picked.first());
        return;
    } else if (id == QLatin1String("type")) {
        m_jpg = index == 1;
    } else if (id == QLatin1String("quality")) {
        m_quality = index;
    } else if (id == QLatin1String("practice")) {
        m_practice = Practice(index);
    }
    rebuild();
}

void EditorExportSheet::onEdited(const QString& id, const QString& text) {
    if (id == QLatin1String("name")) {
        m_name = text;
        return;
    }
    m_pickedText = text;
    m_picked = pagesFromText(text, m_canvas->pageCount());
    rebuild();
    if (!m_picked.isEmpty())
        m_picker->reveal(m_picked.last());
}

QVector<EditorExportSheet::Range> EditorExportSheet::ranges() const {
    return hasMarkedPages() ? QVector<Range>{All, Current, Marked, Custom} : QVector<Range>{All, Current, Custom};
}

QVector<int> EditorExportSheet::pagesFromText(const QString& text, int count) {
    QSet<int> found;
    static const QRegularExpression part(QStringLiteral("(\\d+)(?:\\s*(?:-|–|a|al|hasta)\\s*(\\d+))?"));
    for (auto it = part.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        int from = m.captured(1).toInt(), to = m.capturedLength(2) > 0 ? m.captured(2).toInt() : from;
        if (from > to)
            std::swap(from, to);
        for (int i = std::max(1, from); i <= std::min(count, to); ++i)
            found.insert(i - 1);
    }
    QVector<int> out(found.cbegin(), found.cend());
    std::sort(out.begin(), out.end());
    return out;
}

QString EditorExportSheet::textFromPages(const QVector<int>& pages) {
    QStringList parts;
    for (int i = 0; i < pages.size();) {
        int last = i;
        while (last + 1 < pages.size() && pages.at(last + 1) == pages.at(last) + 1)
            ++last;
        const int from = pages.at(i) + 1, to = pages.at(last) + 1;
        parts.append(to == from ? QString::number(from) : to == from + 1 ? QStringLiteral("%1, %2").arg(from).arg(to)
                                                                        : QStringLiteral("%1-%2").arg(from).arg(to));
        i = last + 1;
    }
    return parts.join(QStringLiteral(", "));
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
    m_name.clear();
    m_picked.clear();
    m_pickedText.clear();
    m_split = false;
    m_practice = Complete;
    m_picker->load(m_canvas);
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
    m_picker->release();
}

void EditorExportSheet::applyEditorTheme(bool dark) {
    EditorSheet::applyEditorTheme(dark);
    m_form->applyEditorTheme(dark);
    m_picker->applyEditorTheme(dark);
    if (isVisible())
        rebuild();
}

void EditorExportSheet::layoutBody(const QRect& body) {
    const bool wide = body.width() >= 640;
    const int split = wide ? body.width() / 2 : 0;
    m_wide = wide; // en una ventana muy estrecha mandan las opciones
    m_stack->setVisible(wide && m_range != Custom);
    m_picker->setVisible(wide && m_range == Custom);
    for (QWidget* side : {static_cast<QWidget*>(m_stack), static_cast<QWidget*>(m_picker)})
        side->setGeometry(body.left() + 22, body.top() + 4, std::max(10, split - 21), body.height() - 22);
    m_form->setGeometry(body.left() + (wide ? split + 23 : 22), body.top() + 6, body.width() - (wide ? split + 33 : 22), body.height() - 6);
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
        if (m_range == Custom && !m_picked.contains(i))
            continue;
        // Sin apuntes, de un PDF solo quedan sus hojas originales.
        if (!m_notes && m_format != Finily && !m_canvas->pdfPageRef(i).valid())
            continue;
        out.append(i);
    }
    return out;
}

bool EditorExportSheet::hasSteps(const QVector<int>& pages) const {
    const auto any = [](const auto& items) {
        return std::any_of(items.cbegin(), items.cend(), [](const auto& item) { return item.step > 0; });
    };
    return std::any_of(pages.cbegin(), pages.cend(), [&](int i) {
        const PageData& page = *m_canvas->pageDataAt(i);
        return any(page.strokes) || any(page.shapes) || any(page.texts) || any(page.images);
    });
}

EditorExportSheet::Practice EditorExportSheet::practice() const {
    return m_format == Pdf && m_notes && hasSteps(chosenPages()) ? m_practice : Complete;
}

QVector<PageData> EditorExportSheet::pagesData(bool blanks) const {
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
        if (blanks) {
            if (isEndlessPage(*m_canvas, i))
                frameForImage(*m_canvas, i, page); // el hueco también ocupa su sitio
            const auto saved = [](const auto& item) { return item.step > 0; };
            page.strokes.removeIf(saved);
            page.shapes.removeIf(saved);
            page.texts.removeIf(saved);
            page.images.removeIf(saved);
        }
        out.append(detachedPage(page));
    }
    return out;
}

void EditorExportSheet::rebuild() {
    if (!m_canvas)
        return;
    int pdf = 0;
    bool anyGrid = false;
    const int count = m_canvas->pageCount();
    for (int i = 0; i < count; ++i) {
        const bool isPdf = m_canvas->pdfPageRef(i).valid();
        pdf += isPdf;
        const auto tpl = m_canvas->pageDataAt(i)->background.value_or(m_canvas->defaultBackgroundTemplate());
        anyGrid = anyGrid || (!isPdf && tpl != BackgroundTemplate::Blank && !isPageTemplate(tpl));
    }
    if (m_range == Marked && !hasMarkedPages())
        m_range = All;

    using Row = EditorFormRow;
    QVector<Row> rows;
    Row format{Row::Segments, QStringLiteral("format")};
    format.options = {QStringLiteral("PDF"), QStringLiteral("Imagen"), QStringLiteral("Finily")};
    format.index = m_format;
    rows.append(format);
    rows.append(Row{Row::Gap});
    Row name{Row::Field, QStringLiteral("name"), QStringLiteral("Nombre")};
    name.value = m_name;
    name.hint = QFileInfo(m_canvas->currentFilePath()).completeBaseName();
    if (name.hint.isEmpty())
        name.hint = QStringLiteral("Finily");
    rows.append(name);
    if (count > 1) {
        const QVector<Range> offered = ranges();
        rows.append({Row::Title, QString(), QStringLiteral("Páginas")});
        Row range{Row::Segments, QStringLiteral("range")};
        for (const Range r : offered)
            range.options.append(r == All ? QStringLiteral("Todas") : r == Current ? QStringLiteral("Esta")
                               : r == Marked ? QStringLiteral("Marcadas") : QStringLiteral("Elegir"));
        range.index = int(offered.indexOf(m_range));
        rows.append(range);
        if (m_range == Custom) {
            rows.append(Row{Row::Gap});
            Row which{Row::Field, QStringLiteral("which"), QStringLiteral("Cuáles")};
            which.value = m_pickedText;
            which.hint = QStringLiteral("1-5, 8");
            rows.append(which);
        }
    }
    const QVector<int> pages = chosenPages();
    if (m_format == Image) {
        rows.append(Row{Row::Gap});
        Row type{Row::Segments, QStringLiteral("type"), QStringLiteral("Tipo")};
        type.options = {QStringLiteral("PNG"), QStringLiteral("JPG")};
        type.index = m_jpg;
        rows.append(type);
        Row quality{Row::Segments, QStringLiteral("quality"), QStringLiteral("Calidad")};
        quality.options = {QStringLiteral("Ligera"), QStringLiteral("Buena"), QStringLiteral("Máxima")};
        quality.index = m_quality;
        rows.append(quality);
    }
    if (m_format == Pdf && m_notes && hasSteps(pages)) {
        rows.append({Row::Title, QString(), QStringLiteral("Lo guardado en «Orden de la clase»")});
        Row practice{Row::Segments, QStringLiteral("practice")};
        practice.options = {QStringLiteral("Incluir"), QStringLiteral("Dejar huecos"), QStringLiteral("Los dos")};
        practice.index = m_practice;
        rows.append(practice);
    }
    if (m_format == Pdf && pages.size() > 1) {
        rows.append(Row{Row::Gap});
        Row split{Row::Switch, QStringLiteral("split"), QStringLiteral("Un PDF por página")};
        split.on = m_split;
        rows.append(split);
    }
    // Solo se ofrece lo que cambia algo en este documento.
    if (m_format != Finily && (anyGrid || pdf > 0)) {
        if (m_format != Pdf || pages.size() < 2) // si no, van en la misma tarjeta que lo de arriba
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
    m_form->setRows(rows);
    m_actionBtn->setActive(!pages.isEmpty() && !m_busy);
    m_stack->setVisible(m_wide && m_range != Custom);
    m_picker->setVisible(m_wide && m_range == Custom);
    m_picker->setPicked(m_picked);
    if (m_range == Custom)
        return; // las miniaturas ya enseñan lo que se guarda

    // La página abierta queda encima del montón, como en la mesa.
    QVector<int> shown = pages;
    if (shown.size() > 4) {
        const int here = int(std::max<qsizetype>(0, pages.indexOf(m_canvas->currentPageIndex())));
        const int first = std::clamp(here - 3, 0, int(pages.size()) - 4);
        shown = pages.mid(first, 4);
    }
    QVector<PageData> data = pagesData(practice() != Complete);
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
    static const QRegularExpression bad(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]"));
    QString name = m_name;
    name = name.replace(bad, QStringLiteral(" ")).simplified();
    if (name.isEmpty() && m_canvas)
        name = QFileInfo(m_canvas->currentFilePath()).completeBaseName();
    if (name.isEmpty() && m_canvas)
        name = m_canvas->pageTitle(m_canvas->currentPageIndex()).replace(bad, QStringLiteral(" ")).simplified();
    if (name.isEmpty())
        name = QStringLiteral("Nota rapida %1").arg(QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd")));
    return name;
}

QString EditorExportSheet::extension() const {
    return m_format == Pdf ? QStringLiteral(".pdf") : m_format == Finily ? QStringLiteral(".finily")
         : m_jpg ? QStringLiteral(".jpg") : QStringLiteral(".png");
}

void EditorExportSheet::askWhere() {
    const QVector<int> pages = chosenPages();
    if (pages.isEmpty() || m_busy)
        return;
    QString dir = readAppSetting(QStringLiteral("export/folder")).toString();
    if (dir.isEmpty() || !QFileInfo(dir).isDir())
        dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    const bool many = manyFiles();
    QString path;
    if (many) {
        path = files::folder(window(), tr("Carpeta para los %1 archivos").arg(pages.size()), dir);
    } else {
        const QString ext = extension();
        const QString filter = m_format == Pdf ? tr("Archivos PDF (*.pdf)") : m_format == Finily ? tr("Cuaderno Finily (*.finily)")
                             : m_jpg ? tr("Imagen JPG (*.jpg)") : tr("Imagen PNG (*.png)");
        // Con nombre propio se respeta tal cual; si no, se dice qué página es para no confundirla con el todo.
        const bool part = m_canvas->pageCount() > 1 && pages.size() == 1;
        const QString suggested = !m_name.trimmed().isEmpty() ? baseName()
                                : part ? QStringLiteral("%1-pag-%2").arg(baseName()).arg(pages.first() + 1)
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
    if (path.isEmpty())
        return;
    writeAppSetting(QStringLiteral("export/folder"), many ? path : QFileInfo(path).absolutePath());
    if (exportTo(path))
        closeSheet();
}

bool EditorExportSheet::manyFiles() const {
    return chosenPages().size() > 1 && (m_format == Image || (m_format == Pdf && m_split));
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

    const Practice kind = practice();
    QVector<PageData> pages = pagesData(kind != Complete);
    const PageLook look = pageLookOf(*m_canvas);
    const bool many = manyFiles();
    // En una carpeta no se pisa nada que ya estuviera.
    const auto freeFile = [ext = extension()](const QDir& dir, const QString& name) {
        QString file = dir.filePath(name + ext);
        for (int copy = 2; QFileInfo::exists(file); ++copy)
            file = dir.filePath(QStringLiteral("%1 (%2)%3").arg(name).arg(copy).arg(ext));
        return file;
    };
    const auto fileFor = [path, many, numbers, freeFile, base = baseName()](int k, const QString& extra = {}) {
        if (many)
            return freeFile(QDir(path), QStringLiteral("%1-pag-%2").arg(base).arg(numbers.at(k) + 1) + extra);
        const QFileInfo chosen(path);
        return extra.isEmpty() ? path : freeFile(chosen.absoluteDir(), chosen.completeBaseName() + extra);
    };
    std::function<QString()> job; // devuelve el aviso final
    if (m_format == Pdf) {
        QVector<PageData> answers = kind == Both ? pagesData(false) : QVector<PageData>();
        for (int k = 0; k < answers.size(); ++k)
            answers[k].notesSheetRect = pages.at(k).notesSheetRect; // las dos hojas, iguales
        job = [pages, answers, look, many, numbers, fileFor] {
            const ThemeConfig theme = effectiveThemeConfig(look.theme, look.customBackground);
            const auto write = [&](const QString& file, const QVector<PageData>& part) {
                return exportPagesToPdf(file, part, theme, look.tpl, look.format, look.templateScale);
            };
            const QString extra = tr(" - respuestas");
            if (!many) {
                if (!write(fileFor(0), pages) || (!answers.isEmpty() && !write(fileFor(0, extra), answers)))
                    return tr("No se pudo guardar el PDF");
                return files::savedNotice(answers.isEmpty() ? tr("PDF guardado ✓") : tr("Práctica y respuestas guardadas ✓"));
            }
            for (int k = 0; k < pages.size(); ++k)
                if (!write(fileFor(k), {pages.at(k)}) || (!answers.isEmpty() && !write(fileFor(k, extra), {answers.at(k)})))
                    return tr("No se pudo guardar la página %1").arg(numbers.at(k) + 1);
            return files::savedNotice(tr("%1 PDF guardados ✓").arg(pages.size() + answers.size()));
        };
    } else if (m_format == Image) {
        QVector<double> aspects;
        for (int i : numbers)
            aspects.append(frameForImage(*m_canvas, i, pages[aspects.size()]));
        constexpr double kSides[3] = {1600.0, 3200.0, 4800.0};
        job = [pages, look, numbers, aspects, many, fileFor, jpg = m_jpg, side = kSides[m_quality]] {
            for (int k = 0; k < pages.size(); ++k) {
                const QSize px = QSizeF(aspects.at(k), 1.0).scaled(side, side, Qt::KeepAspectRatio).toSize();
                QImage out = renderPageImage(pages.at(k), look, px);
                if (!out.isNull()) {
                    QPainter p(&out);
                    const bool pdf = std::any_of(pages.at(k).images.cbegin(), pages.at(k).images.cend(), [](const ImageItem& i) { return i.isPdfPage; });
                    const auto& backdrop = pages.at(k).backdrop;
                    const bool dark = !pdf && effectiveThemeConfig(look.theme, backdrop && backdrop->isValid() ? backdrop->solidColor : look.customBackground).isDark;
                    drawWatermark(p, out.rect(), dark, watermark(WatermarkPlace::Export));
                }
                if (!out.save(fileFor(k), jpg ? "JPG" : "PNG", jpg ? 92 : -1))
                    return tr("No se pudo guardar la página %1").arg(numbers.at(k) + 1);
            }
            return files::savedNotice(many ? tr("%1 imágenes guardadas ✓").arg(pages.size()) : tr("Imagen guardada ✓"));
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
