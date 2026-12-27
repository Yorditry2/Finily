#include "ui/editor/EditorPaperSheet.h"

#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/PageTemplates.h"
#include "engine/UserTemplates.h"
#include "ui/CanvasWidget.h"
#include "ui/FileDialogs.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorColorPopover.h"
#include "ui/home/SheetWidgets.h"

#include <QFileInfo>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <array>
#include <cmath>

namespace finily {

namespace {

struct PaperSwatch {
    const char* hex;
    const char* name;
};

constexpr std::array<PaperSwatch, 7> kSwatches = {{
    {"#FFFFFF", "Blanco"},
    {"#F8F4E8", "Crema"},
    {"#F3EFE6", "Cálido"},
    {"#EFF1F5", "Gris"},
    {"#16302A", "Verde"},
    {"#1B2A4A", "Azul"},
    {"#1A1B22", "Negro"},
}};

struct PatternTile {
    BackgroundTemplate tpl;
    const char* name;
};

constexpr std::array<PatternTile, 8> kPatterns = {{
    {BackgroundTemplate::Blank, "Lisa"},
    {BackgroundTemplate::Grid, "Cuadrícula"},
    {BackgroundTemplate::Dots, "Puntos"},
    {BackgroundTemplate::Ruled, "Rayas"},
    {BackgroundTemplate::Engineering, "Milimetrado"},
    {BackgroundTemplate::Isometric, "Isométrica"},
    {BackgroundTemplate::Cornell, "Cornell"},
    {BackgroundTemplate::School, "Escolar"},
}};

constexpr std::array<PatternTile, 7> kExtraTemplates = {{
    {BackgroundTemplate::Schedule, "Horario"},
    {BackgroundTemplate::WeekPlan, "Semana"},
    {BackgroundTemplate::CornellNotes, "Cornell hoja"},
    {BackgroundTemplate::ClassBoard, "Pizarra"},
    {BackgroundTemplate::TodoList, "Pendientes"},
    {BackgroundTemplate::Flashcards, "Fichas"},
    {BackgroundTemplate::TwoColumn, "Dos columnas"},
}};

bool isLandscapeFormat(PageFormat f) {
    return f == PageFormat::A4Landscape || f == PageFormat::A5Landscape
        || f == PageFormat::LetterLandscape || f == PageFormat::LegalLandscape
        || f == PageFormat::Slide16x9 || f == PageFormat::Tablet;
}

bool supportsOrientation(PageFormat f) {
    return f != PageFormat::Infinite && f != PageFormat::Square && f != PageFormat::Slide16x9;
}

PageFormat withOrientation(PageFormat f, bool landscape) {
    switch (f) {
    case PageFormat::A4:
    case PageFormat::A4Landscape: return landscape ? PageFormat::A4Landscape : PageFormat::A4;
    case PageFormat::A5:
    case PageFormat::A5Landscape: return landscape ? PageFormat::A5Landscape : PageFormat::A5;
    case PageFormat::Letter:
    case PageFormat::LetterLandscape: return landscape ? PageFormat::LetterLandscape : PageFormat::Letter;
    case PageFormat::Legal:
    case PageFormat::LegalLandscape: return landscape ? PageFormat::LegalLandscape : PageFormat::Legal;
    case PageFormat::Tablet:
    case PageFormat::TabletPortrait: return landscape ? PageFormat::Tablet : PageFormat::TabletPortrait;
    default: return f;
    }
}

QString formatName(PageFormat f) {
    switch (f) {
    case PageFormat::Infinite: return QStringLiteral("Pizarra infinita");
    case PageFormat::A4:
    case PageFormat::A4Landscape: return QStringLiteral("A4");
    case PageFormat::A5:
    case PageFormat::A5Landscape: return QStringLiteral("A5");
    case PageFormat::Letter:
    case PageFormat::LetterLandscape: return QStringLiteral("Carta");
    case PageFormat::Legal:
    case PageFormat::LegalLandscape: return QStringLiteral("Legal");
    case PageFormat::Square: return QStringLiteral("Cuadrado (1:1)");
    case PageFormat::Slide16x9: return QStringLiteral("Panorámica (16:9)");
    case PageFormat::Tablet:
    case PageFormat::TabletPortrait: return QStringLiteral("Tableta");
    }
    return QStringLiteral("A4");
}

QString templateName(BackgroundTemplate tpl) {
    if (isUserTemplate(tpl)) {
        const QString name = userTemplateName(tpl);
        return name.isEmpty() ? QStringLiteral("Plantilla propia") : name;
    }
    for (const PatternTile& t : kPatterns)
        if (t.tpl == tpl)
            return QString::fromUtf8(t.name);
    for (const PatternTile& t : kExtraTemplates)
        if (t.tpl == tpl)
            return QString::fromUtf8(t.name);
    return QStringLiteral("Lisa");
}

bool hasSpacingControl(BackgroundTemplate tpl) {
    return tpl != BackgroundTemplate::Blank && !isPageTemplate(tpl) && !isUserTemplate(tpl);
}

bool isSameBaseFormat(PageFormat a, PageFormat b) {
    if (a == PageFormat::Infinite || b == PageFormat::Infinite)
        return a == b;
    return withOrientation(a, false) == withOrientation(b, false);
}

QVector<PageFormat> formatChoices() {
    QVector<PageFormat> list;
    if (tabletUi())
        list.append(PageFormat::Tablet);
    list << PageFormat::A4 << PageFormat::Letter << PageFormat::A5 << PageFormat::Legal
         << PageFormat::Square << PageFormat::Slide16x9 << PageFormat::Infinite;
    return list;
}

QImage renderForegroundCache(const PageData& page, const QRectF& worldBounds, bool lightHlBg, qreal dpr) {
    if (worldBounds.isEmpty() || worldBounds.width() <= 1.0 || worldBounds.height() <= 1.0)
        return {};
    const qreal maxLogical = 560.0;
    const qreal ar = worldBounds.width() / worldBounds.height();
    const QSizeF logical = ar >= 1.0 ? QSizeF(maxLogical, std::max(32.0, maxLogical / ar))
                                     : QSizeF(std::max(32.0, maxLogical * ar), maxLogical);
    const QSize px(std::max(16, qRound(logical.width() * dpr)),
                   std::max(16, qRound(logical.height() * dpr)));
    QImage out(px, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const qreal sx = double(px.width()) / worldBounds.width();
    const qreal sy = double(px.height()) / worldBounds.height();
    p.scale(sx, sy);
    p.translate(-worldBounds.left(), -worldBounds.top());
    for (bool pdf : {true, false}) {
        for (const ImageItem& item : page.images) {
            if (item.isPdfPage != pdf || item.image.isNull())
                continue;
            drawImageItem(p, item, item.image);
        }
    }
    for (const ShapeItem& shape : page.shapes)
        if (shape.kind == ShapeKind::ShadedRegion)
            drawShape(p, shape);
    for (const Stroke& stroke : page.strokes)
        if (stroke.tool == ToolType::Highlighter)
            drawStroke(p, stroke, lightHlBg);
    for (const ShapeItem& shape : page.shapes)
        if (shape.kind != ShapeKind::ShadedRegion)
            drawShape(p, shape);
    for (const Stroke& stroke : page.strokes)
        if (stroke.tool != ToolType::Highlighter)
            drawStroke(p, stroke, lightHlBg);
    for (const TextItem& item : page.texts)
        drawTextItem(p, item);
    p.end();
    out.setDevicePixelRatio(dpr);
    return out;
}

} // namespace

// Vista previa en vivo: rasteriza la tinta una sola vez al abrir y recompone fondo/trama en < 0.5 ms.
class PaperLivePreview : public QWidget {
public:
    explicit PaperLivePreview(QWidget* parent) : QWidget(parent) {
        m_pal = editorPaletteFor(false);
    }

    void capture(const PageData* page, PageFormat docFormat) {
        release();
        if (!page)
            return;
        m_hasPdf = std::any_of(page->images.cbegin(), page->images.cend(),
                               [](const ImageItem& item) { return item.isPdfPage && !item.rect.isEmpty(); });
        m_hasHighlighter = std::any_of(page->strokes.cbegin(), page->strokes.cend(),
                                       [](const Stroke& s) { return s.tool == ToolType::Highlighter; });
        m_hasContent = !page->strokes.isEmpty() || !page->shapes.isEmpty()
                    || !page->images.isEmpty() || !page->texts.isEmpty();
        if (!m_hasContent)
            return;
        QRectF bounds = !page->notesSheetRect.isEmpty() ? page->notesSheetRect : sheetRectForPageFormat(docFormat);
        if (m_hasPdf) {
            for (const ImageItem& item : page->images) {
                if (item.isPdfPage && !item.rect.isEmpty()) {
                    bounds = item.rect;
                    break;
                }
            }
        }
        if (bounds.isEmpty()) {
            bounds = contentBounds(*page);
            if (bounds.isEmpty())
                return;
            bounds.adjust(-28.0, -28.0, 28.0, 28.0);
        }
        const qreal dpr = std::clamp(devicePixelRatioF(), 1.0, 2.0);
        m_fgLight = renderForegroundCache(*page, bounds, true, dpr);
        if (m_hasHighlighter)
            m_fgDark = renderForegroundCache(*page, bounds, false, dpr);
    }

    void setStyle(ThemeId themeId, const QColor& color, BackgroundTemplate tpl, double scale, PageFormat format, bool darkUi) {
        m_themeId = themeId;
        m_color = color.isValid() ? color : QColor(Qt::white);
        m_tpl = tpl;
        m_scale = clampTemplateScale(scale);
        m_format = format;
        m_dark = darkUi;
        m_pal = editorPaletteFor(darkUi);
        update();
    }

    void release() {
        m_fgLight = {};
        m_fgDark = {};
        m_hasContent = false;
        m_hasHighlighter = false;
        m_hasPdf = false;
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.subtle);
        p.drawRoundedRect(QRectF(rect()), 18.0, 18.0);

        const QRectF stage = QRectF(rect()).adjusted(24.0, 24.0, -24.0, m_hasPdf ? -72.0 : -56.0);
        const QRectF rawSheet = sheetRectForPageFormat(m_format);
        const QRectF sheetWorld = rawSheet.isEmpty() ? QRectF(0.0, 0.0, 960.0, 600.0) : rawSheet;
        const QSizeF fit = sheetWorld.size().scaled(stage.size(), Qt::KeepAspectRatio);
        QRectF box(QPointF(), fit);
        box.moveCenter(stage.center());

        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, m_dark ? 78 : 26));
        p.drawRoundedRect(box.translated(0.0, 4.0), 12.0, 12.0);

        QPainterPath clip;
        clip.addRoundedRect(box, 12.0, 12.0);
        p.save();
        p.setClipPath(clip);
        p.fillRect(box, m_color);

        const ThemeConfig pageTheme = effectiveThemeConfig(m_themeId, m_color);
        const double previewZoom = box.width() / std::max(1.0, sheetWorld.width());
        if (m_tpl != BackgroundTemplate::Blank) {
            p.save();
            p.translate(box.topLeft());
            p.scale(previewZoom, previewZoom);
            p.translate(-sheetWorld.topLeft());
            drawBackgroundTemplate(p, m_tpl, pageTheme, Viewport{0.0, 0.0, 1.0}, sheetWorld, m_scale, sheetWorld);
            p.restore();
        }

        const QImage& fg = (pageTheme.isDark && m_hasHighlighter && !m_fgDark.isNull()) ? m_fgDark : m_fgLight;
        if (m_hasContent && !fg.isNull()) {
            const QSizeF fgLogical = QSizeF(fg.size()) / std::max(1.0, fg.devicePixelRatio());
            const QSizeF fgFit = fgLogical.scaled(box.adjusted(8.0, 8.0, -8.0, -8.0).size(), Qt::KeepAspectRatio);
            QRectF target(QPointF(), fgFit);
            target.moveCenter(box.center());
            p.drawImage(target, fg);
        }
        p.restore();

        p.setPen(QPen(m_dark ? QColor(255, 255, 255, 48) : QColor(0, 0, 0, 36), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(clip);

        QStringList parts = {formatName(m_format)};
        if (supportsOrientation(m_format))
            parts.append(isLandscapeFormat(m_format) ? QStringLiteral("Horizontal") : QStringLiteral("Vertical"));
        parts.append(templateName(m_tpl));
        if (hasSpacingControl(m_tpl))
            parts.append(QStringLiteral("%1%").arg(qRound(m_scale * 100.0)));
        p.setFont(editorFont(13.5, QFont::Medium));
        p.setPen(m_pal.text2);
        const qreal capY = m_hasPdf ? height() - 48.0 : height() - 36.0;
        p.drawText(QRectF(16.0, capY, width() - 32.0, 22.0), Qt::AlignCenter, parts.join(QStringLiteral(" · ")));
        if (m_hasPdf) {
            p.setFont(editorFont(12.0, QFont::Medium));
            p.drawText(QRectF(16.0, height() - 26.0, width() - 32.0, 18.0), Qt::AlignCenter,
                       QStringLiteral("Esta hoja tiene un PDF encima del fondo"));
        }
    }

private:
    QImage m_fgLight;
    QImage m_fgDark;
    ThemeId m_themeId = ThemeId::PaperLight;
    QColor m_color{Qt::white};
    BackgroundTemplate m_tpl = BackgroundTemplate::Grid;
    double m_scale = 1.0;
    PageFormat m_format = PageFormat::A4;
    EditorPalette m_pal;
    bool m_dark = false;
    bool m_hasContent = false;
    bool m_hasHighlighter = false;
    bool m_hasPdf = false;
};

EditorPaperSheet::EditorPaperSheet(CanvasWidget* canvas, QWidget* parent)
    : EditorSheet(QSize(940, 640), QStringLiteral("Papel"), QStringLiteral("Aplicar"), true, parent),
      m_canvas(canvas) {
    m_preview = new PaperLivePreview(m_card);
    m_form = new EditorForm(m_card);
    m_backBtn = new EditorPillButton(QStringLiteral("Atrás"), false, m_card);
    m_backBtn->hide();
    connect(m_backBtn, &EditorPillButton::clicked, this, &EditorPaperSheet::goBack);

    m_colors = new EditorColorPopover(m_card);
    m_colors->setDropperVisible(false);
    connect(m_colors, &EditorColorPopover::colorPicked, this, [this](const QColor& c) {
        if (!c.isValid())
            return;
        m_color = c;
        updatePreview();
        rebuild(true);
    });
    connect(m_colors, &EditorColorPopover::finished, m_colors, &QWidget::hide);
    for (QWidget* w : {static_cast<QWidget*>(m_form), static_cast<QWidget*>(m_preview), static_cast<QWidget*>(m_card)})
        w->installEventFilter(this);

    connect(m_form, &EditorForm::tapped, this, &EditorPaperSheet::onTapped);
    connect(m_form, &EditorForm::segmentPicked, this, &EditorPaperSheet::onPicked);
    connect(m_form, &EditorForm::sliderChanged, this, [this](const QString& id, double value) {
        if (id != QLatin1String("scale"))
            return;
        m_scale = clampTemplateScale(value);
        m_form->setRowValue(QStringLiteral("scale"), QStringLiteral("%1%").arg(qRound(m_scale * 100.0)));
        updatePreview();
    });
    connect(this, &EditorSheet::accepted, this, [this] {
        if (m_canvas)
            m_canvas->applyPaperStyle(m_color, m_tpl, m_scale, m_format, m_currentPageOnly);
        emit applied();
        closeSheet();
    });
}

void EditorPaperSheet::openPaper() {
    if (!m_canvas)
        return;
    m_subView.clear();
    if (m_colors)
        m_colors->hide();
    m_themeId = m_canvas->themeId();
    m_color = m_canvas->paperColor();
    m_tpl = m_canvas->backgroundTemplate();
    m_scale = clampTemplateScale(m_canvas->templateScale());
    m_format = m_canvas->pageFormat();
    m_currentPageOnly = m_canvas->currentPageHasCustomStyle();
    m_preview->capture(m_canvas->pageDataAt(m_canvas->currentPageIndex()), m_format);
    setSheetTitle(QStringLiteral("Papel"));
    m_backBtn->hide();
    if (m_cancelBtn)
        m_cancelBtn->show();
    updatePreview();
    rebuild(false);
    openSheet();
}

bool EditorPaperSheet::goBack() {
    if (m_colors && m_colors->isVisible()) {
        m_colors->hide();
        return true;
    }
    if (m_subView.isEmpty())
        return false;
    setSubView(QString());
    return true;
}

void EditorPaperSheet::setSubView(const QString& subView) {
    m_subView = subView;
    const bool sub = !m_subView.isEmpty();
    m_backBtn->setVisible(sub);
    if (m_cancelBtn)
        m_cancelBtn->setVisible(!sub);
    setSheetTitle(m_subView == QLatin1String("templates") ? QStringLiteral("Plantillas")
                  : m_subView == QLatin1String("format") ? QStringLiteral("Tamaño de hoja")
                                                         : QStringLiteral("Papel"));
    if (m_backBtn->isVisible())
        m_backBtn->move(m_cancelBtn ? m_cancelBtn->x() : 12, 12);
    rebuild(false);
}

void EditorPaperSheet::applyEditorTheme(bool dark) {
    EditorSheet::applyEditorTheme(dark);
    m_form->applyEditorTheme(dark);
    m_backBtn->applyEditorTheme(dark);
    m_colors->applyEditorTheme(dark);
    updatePreview();
}

void EditorPaperSheet::layoutBody(const QRect& body) {
    const bool wide = body.width() >= 640;
    const int leftW = wide ? int(body.width() * 0.44) : 0;
    m_preview->setVisible(wide);
    m_preview->setGeometry(body.left() + 22, body.top() + 6, std::max(10, leftW - 22), std::max(10, body.height() - 28));
    const int formX = body.left() + (wide ? leftW + 18 : 22);
    m_form->setGeometry(formX, body.top() + 6, std::max(10, body.right() - formX - 12), std::max(10, body.height() - 10));
    if (m_backBtn->isVisible())
        m_backBtn->move(m_cancelBtn ? m_cancelBtn->x() : 12, 12);
}

void EditorPaperSheet::hideEvent(QHideEvent* event) {
    EditorSheet::hideEvent(event);
    if (m_colors)
        m_colors->hide();
    m_preview->release();
}

bool EditorPaperSheet::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::MouseButtonPress && m_colors && m_colors->isVisible() && watched != m_colors) {
        const auto* me = static_cast<QMouseEvent*>(event);
        const QPoint localInColors = m_colors->mapFromGlobal(me->globalPosition().toPoint());
        if (!m_colors->rect().contains(localInColors)) {
            m_colors->hide();
            event->accept();
            return true;
        }
    }
    return EditorSheet::eventFilter(watched, event);
}

void EditorPaperSheet::updatePreview() {
    m_preview->setStyle(m_themeId, m_color, m_tpl, m_scale, m_format, m_dark);
}

void EditorPaperSheet::openCustomColor() {
    m_colors->applyEditorTheme(m_dark);
    m_colors->setPaletteMode(false);
    m_colors->setColor(m_color);
    m_colors->move((m_card->width() - m_colors->width()) / 2, (m_card->height() - m_colors->height()) / 2);
    m_colors->show();
    m_colors->raise();
}

void EditorPaperSheet::importUserTemplate() {
    const QString path = files::open(window(), QStringLiteral("Cargar plantilla propia"), QString(),
                                     QStringLiteral("Imágenes o PDF (*.png *.jpg *.jpeg *.webp *.pdf)"));
    if (path.isEmpty())
        return;
    if (const auto added = addUserTemplate(path)) {
        m_tpl = *added;
        updatePreview();
        setSubView(QString());
    }
}

void EditorPaperSheet::onTapped(const QString& id) {
    if (id == QLatin1String("templates")) {
        setSubView(QStringLiteral("templates"));
    } else if (id == QLatin1String("format")) {
        setSubView(QStringLiteral("format"));
    } else if (id == QLatin1String("importTpl")) {
        importUserTemplate();
    } else if (id.startsWith(QLatin1String("fmt_"))) {
        const PageFormat chosen = static_cast<PageFormat>(id.mid(4).toInt());
        if (supportsOrientation(chosen) && supportsOrientation(m_format))
            m_format = withOrientation(chosen, isLandscapeFormat(m_format));
        else
            m_format = chosen;
        updatePreview();
        setSubView(QString());
    }
}

void EditorPaperSheet::onPicked(const QString& id, int index) {
    if (id == QLatin1String("scope")) {
        m_currentPageOnly = (index == 0);
        rebuild(true);
    } else if (id == QLatin1String("colors")) {
        if (index == int(kSwatches.size())) {
            openCustomColor();
            return;
        }
        m_color = QColor(QLatin1String(kSwatches[size_t(index)].hex));
        updatePreview();
        rebuild(true);
    } else if (id == QLatin1String("patterns")) {
        m_tpl = kPatterns[size_t(index)].tpl;
        updatePreview();
        rebuild(true);
    } else if (id == QLatin1String("orientation")) {
        m_format = withOrientation(m_format, index == 1);
        updatePreview();
        rebuild(true);
    } else if (id == QLatin1String("extraTpls")) {
        if (index < int(kExtraTemplates.size())) {
            m_tpl = kExtraTemplates[size_t(index)].tpl;
        } else {
            const auto mine = userTemplates();
            const int ui = index - int(kExtraTemplates.size());
            if (ui >= 0 && ui < mine.size())
                m_tpl = mine.at(ui).tpl;
        }
        updatePreview();
        setSubView(QString());
    }
}

void EditorPaperSheet::rebuild(bool keepScroll) {
    QVector<EditorFormRow> rows;
    using Row = EditorFormRow;

    if (m_subView == QLatin1String("templates")) {
        rows.append({Row::Action, QStringLiteral("importTpl"), QStringLiteral("Cargar plantilla propia (imagen o PDF)")});
        rows.append(Row{Row::Gap});
        rows.append({Row::Title, {}, QStringLiteral("Plantillas de hoja y mías")});

        const QVector<UserTemplate> mine = userTemplates();
        QVector<BackgroundTemplate> tpls;
        QStringList labels;
        int activeIdx = -1;
        for (const PatternTile& t : kExtraTemplates) {
            if (t.tpl == m_tpl)
                activeIdx = int(tpls.size());
            tpls.append(t.tpl);
            labels.append(QString::fromUtf8(t.name));
        }
        for (const UserTemplate& u : mine) {
            if (u.tpl == m_tpl)
                activeIdx = int(tpls.size());
            tpls.append(u.tpl);
            labels.append(u.name.size() > 14 ? u.name.left(13) + QStringLiteral("…") : u.name);
        }
        Row tiles;
        tiles.kind = Row::Tiles;
        tiles.id = QStringLiteral("extraTpls");
        tiles.options = labels;
        tiles.index = activeIdx;
        const QColor paper = m_color;
        tiles.tile = [tpls, paper](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
            const BackgroundTemplate tpl = tpls.at(i);
            const QSizeF ratio(3.0, 4.0);
            QRectF box(QPointF(), ratio.scaled(r.size(), Qt::KeepAspectRatio));
            box.moveCenter(r.center());
            QPainterPath shape;
            shape.addRoundedRect(box, 6.0, 6.0);
            p.save();
            p.setClipPath(shape);
            if (isUserTemplate(tpl)) {
                const QImage img = userTemplateImage(tpl);
                if (!img.isNull())
                    p.drawImage(box, img);
                else
                    p.fillRect(box, paper);
            } else {
                p.fillRect(box, paper);
                paintPattern(p, box, tpl, 9.0, isDarkPaper(paper));
            }
            p.restore();
            p.setPen(QPen(pal.sep, 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawPath(shape);
        };
        rows.append(tiles);
        m_form->setRows(rows, keepScroll);
        return;
    }

    if (m_subView == QLatin1String("format")) {
        rows.append({Row::Title, {}, QStringLiteral("Elige el formato")});
        for (PageFormat f : formatChoices()) {
            rows.append({Row::Check, QStringLiteral("fmt_%1").arg(int(f)), formatName(f), QString(),
                         isSameBaseFormat(f, m_format)});
        }
        m_form->setRows(rows, keepScroll);
        return;
    }

    // Vista principal
    rows.append({Row::Segments, QStringLiteral("scope"), QStringLiteral("Aplicar a"), {}, false, true,
                 {QStringLiteral("Solo esta hoja"), QStringLiteral("Todo el cuaderno")},
                 m_currentPageOnly ? 0 : 1});

    rows.append({Row::Title, {}, QStringLiteral("Color de fondo")});
    int colorIdx = int(kSwatches.size()); // «Otro» si es personalizado
    QStringList colorLabels;
    for (int i = 0; i < int(kSwatches.size()); ++i) {
        colorLabels.append(QString::fromUtf8(kSwatches[size_t(i)].name));
        if (QColor(QLatin1String(kSwatches[size_t(i)].hex)).rgb() == m_color.rgb())
            colorIdx = i;
    }
    colorLabels.append(QStringLiteral("Otro"));
    Row colorTiles;
    colorTiles.kind = Row::Tiles;
    colorTiles.id = QStringLiteral("colors");
    colorTiles.options = colorLabels;
    colorTiles.index = colorIdx;
    const QColor activeColor = m_color;
    const bool isCustomColor = (colorIdx == int(kSwatches.size()));
    colorTiles.tile = [activeColor, isCustomColor](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
        const QSizeF sw(38.0, 38.0);
        QRectF box(QPointF(), sw);
        box.moveCenter(r.center());
        if (i < int(kSwatches.size())) {
            const QColor c(QLatin1String(kSwatches[size_t(i)].hex));
            p.setPen(QPen(pal.sep, 1.0));
            p.setBrush(c);
            p.drawRoundedRect(box, 11.0, 11.0);
            return;
        }
        if (isCustomColor) {
            p.setPen(QPen(pal.sep, 1.0));
            p.setBrush(activeColor);
            p.drawRoundedRect(box, 11.0, 11.0);
            const QColor fg = isDarkPaper(activeColor) ? QColor(Qt::white) : QColor(Qt::black);
            paintUiIcon(&p, box.adjusted(11.0, 11.0, -11.0, -11.0), QStringLiteral("plus"), fg);
        } else {
            p.setPen(QPen(pal.sep, 1.0));
            p.setBrush(pal.fill1);
            p.drawRoundedRect(box, 11.0, 11.0);
            paintUiIcon(&p, box.adjusted(10.0, 10.0, -10.0, -10.0), QStringLiteral("plus"), pal.text2);
        }
    };
    rows.append(colorTiles);

    rows.append({Row::Title, {}, QStringLiteral("Trama")});
    int tplIdx = -1;
    QStringList tplLabels;
    for (int i = 0; i < int(kPatterns.size()); ++i) {
        tplLabels.append(QString::fromUtf8(kPatterns[size_t(i)].name));
        if (kPatterns[size_t(i)].tpl == m_tpl)
            tplIdx = i;
    }
    Row tplTiles;
    tplTiles.kind = Row::Tiles;
    tplTiles.id = QStringLiteral("patterns");
    tplTiles.options = tplLabels;
    tplTiles.index = tplIdx;
    const QColor paper = m_color;
    tplTiles.tile = [paper](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
        const QSizeF ratio(3.0, 4.0);
        QRectF box(QPointF(), ratio.scaled(r.size(), Qt::KeepAspectRatio));
        box.moveCenter(r.center());
        QPainterPath shape;
        shape.addRoundedRect(box, 6.0, 6.0);
        p.save();
        p.setClipPath(shape);
        p.fillRect(box, paper);
        paintPattern(p, box, kPatterns[size_t(i)].tpl, 9.0, isDarkPaper(paper));
        p.restore();
        p.setPen(QPen(pal.sep, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(shape);
    };
    rows.append(tplTiles);
    rows.append(Row{Row::Gap});
    const bool usingExtra = (tplIdx < 0);
    rows.append({Row::Link, QStringLiteral("templates"), QStringLiteral("Más plantillas y mías"),
                 usingExtra ? templateName(m_tpl) : QStringLiteral("Ver todas")});

    if (hasSpacingControl(m_tpl)) {
        Row scaleRow;
        scaleRow.kind = Row::Slider;
        scaleRow.id = QStringLiteral("scale");
        scaleRow.text = QStringLiteral("Milimetraje / separación");
        scaleRow.value = QStringLiteral("%1%").arg(qRound(m_scale * 100.0));
        scaleRow.sliderMin = 0.50;
        scaleRow.sliderMax = 2.20;
        scaleRow.sliderStep = 0.05;
        scaleRow.sliderValue = m_scale;
        rows.append(scaleRow);
    }

    rows.append({Row::Title, {}, QStringLiteral("Hoja y orientación")});
    if (supportsOrientation(m_format)) {
        rows.append({Row::Segments, QStringLiteral("orientation"), QStringLiteral("Orientación"), {}, false, true,
                     {QStringLiteral("Vertical"), QStringLiteral("Horizontal")},
                     isLandscapeFormat(m_format) ? 1 : 0});
    }
    rows.append({Row::Link, QStringLiteral("format"), QStringLiteral("Tamaño de hoja"), formatName(m_format)});

    if (m_currentPageOnly) {
        rows.append({Row::Note, {}, QStringLiteral("El color y la trama se aplican solo a esta hoja; la separación y el formato al cuaderno.")});
    }
    m_form->setRows(rows, keepScroll);
}

} // namespace finily
