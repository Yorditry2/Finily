#include "ui/home/NewBoardSheet.h"

#include "ui/home/BoardColorPopover.h"
#include "ui/home/SheetWidgets.h"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

namespace finily {
namespace {

const int kCardW = tabletUi() ? 1000 : 880;
constexpr int kCardH = 470;
const int kOptionsW = tabletUi() ? 430 : 386;

const QVector<QColor>& quickBoardColors() {
    static const QVector<QColor> kColors = {
        QColor("#FFFFFF"), QColor("#F8F4E8"), QColor("#EFF1F5"),
        QColor("#16302A"), QColor("#1B2A4A"), QColor("#1A1B22"),
    };
    return kColors;
}

const QStringList& quickBoardNames() {
    static const QStringList kNames = {
        QStringLiteral("Blanco"), QStringLiteral("Crema"), QStringLiteral("Gris"),
        QStringLiteral("Verde"), QStringLiteral("Azul"), QStringLiteral("Negro"),
    };
    return kNames;
}

} // namespace

// La pizarra tal como quedará, a lo ancho de la hoja.
class BoardPreview : public SheetPiece {
public:
    explicit BoardPreview(QWidget* parent) : SheetPiece(parent) {
        setMinimumSize(180, 122);
        setMaximumSize(400, 271);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    QSize sizeHint() const override { return {400, 271}; }
    void setLook(const QColor& paper, BackgroundTemplate tpl) {
        m_paper = paper;
        m_tpl = tpl;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        begin(p);
        constexpr qreal kRatio = 400.0 / 271.0;
        qreal bw = width();
        qreal bh = bw / kRatio;
        if (bh > height()) {
            bh = height();
            bw = bh * kRatio;
        }
        const QRectF board((width() - bw) * 0.5, (height() - bh) * 0.5, bw, bh);
        QPainterPath clip;
        clip.addRoundedRect(board, 20, 20);
        p.fillPath(clip, m_paper);
        p.save();
        p.setClipPath(clip);
        p.setOpacity(0.6);
        paintPattern(p, board, m_tpl, 20.6 * (bw / 400.0), isDarkPaper(m_paper));
        p.restore();
        p.setPen(QPen(m_dark ? QColor(255, 255, 255, 40) : QColor(0, 0, 0, 26), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(board.adjusted(0.5, 0.5, -0.5, -0.5), 19.5, 19.5);
    }

private:
    QColor m_paper;
    BackgroundTemplate m_tpl = BackgroundTemplate::Grid;
};

NewBoardSheet::NewBoardSheet(QWidget* parent)
    : GlassSheet(parent) {
    setCardWidth(kCardW);
    setBodyMargins(26, 0, 18, 18);
    auto* row = new QHBoxLayout;
    row->setSpacing(36);
    bodyLayout()->addLayout(row, 1);
    auto* left = new QVBoxLayout;
    left->setSpacing(18);
    row->addLayout(left, 1);
    m_preview = new BoardPreview(cardWidget());
    left->addStretch();
    left->addWidget(m_preview, 1);
    m_nameEdit = makeSheetName(QStringLiteral("Nombre de la pizarra"), cardWidget());
    connect(m_nameEdit, &QLineEdit::returnPressed, this, [this] { onConfirmed(); });
    m_nameEdit->setFixedWidth(290);
    left->addWidget(m_nameEdit, 0, Qt::AlignHCenter);
    left->addStretch();

    QVBoxLayout* col = nullptr;
    row->addWidget(makeSheetScroll(kOptionsW, cardWidget(), &col));
    col->addWidget(makeSheetLabel(QStringLiteral("Fondo"), nullptr));
    m_dots = new ColorDots;
    m_dots->setColors(quickBoardColors(), quickBoardNames());
    connect(m_dots, &ColorDots::picked, this, [this](int i) {
        closePopovers();
        applyBackgroundColor(quickBoardColors().at(i));
    });
    connect(m_dots, &ColorDots::moreClicked, this, &NewBoardSheet::openColorPopover);
    col->addWidget(m_dots);

    col->addWidget(makeSheetLabel(QStringLiteral("Plantilla"), nullptr));
    m_templates = new TemplateTiles(kOptionsW);
    connect(m_templates, &TemplateTiles::picked, this, [this](BackgroundTemplate t) {
        m_spec.tpl = t;
        refreshState();
    });
    col->addWidget(m_templates);

    m_rows = new FormGroup;
    m_rows->addRow(QStringLiteral("Carpeta"));
    m_rows->addRow(QStringLiteral("Etiqueta"));
    connect(m_rows, &FormGroup::rowClicked, this, &NewBoardSheet::openRow);
    col->addSpacing(18);
    col->addWidget(m_rows);
    col->addStretch(1);

    // Popovers hermanos en HomeScreen (evita Qt::Popup y no deforma la hoja).
    m_colorPop = new BoardColorPopover(parent);
    connect(m_colorPop, &BoardColorPopover::colorChanged, this, &NewBoardSheet::applyBackgroundColor);
    m_locPop = new LocationPopover(parent);
    connect(m_locPop, &LocationPopover::picked, this, [this](const QString& rel) {
        m_spec.folderRelativePath = rel;
        refreshState();
    });
    m_tagPop = new TagPickPopover(parent);
    connect(m_tagPop, &TagPickPopover::selectionChanged, this, [this](const QStringList& ids) {
        m_spec.tagIds = ids;
        refreshState();
    });
    connect(m_tagPop, &TagPickPopover::newTagRequested, this, &NewBoardSheet::tagCreateRequested);
}

void NewBoardSheet::openRow(int row) {
    QWidget* pop = row == 0 ? static_cast<QWidget*>(m_locPop) : static_cast<QWidget*>(m_tagPop);
    const bool wasOpen = pop->isVisible() && !(row == 0 ? m_locPop->isClosing() : m_tagPop->isClosing());
    closePopovers();
    if (wasOpen || !parentWidget())
        return;
    const QRect anchor = m_rows->rowRectIn(parentWidget(), row);
    if (row == 0) {
        m_locPop->setEntries(locationEntries(m_folders, QStringLiteral("Ninguna")));
        m_locPop->setCurrent(m_spec.folderRelativePath);
        m_locPop->popup(anchor);
    } else {
        m_tagPop->setTags(m_tags);
        m_tagPop->setSelectedTags(m_spec.tagIds);
        m_tagPop->popup(anchor);
    }
}

void NewBoardSheet::setFolders(const QVector<FolderMeta>& folders) {
    m_folders = folders;
}

void NewBoardSheet::setTags(const QVector<TagInfo>& tags) {
    m_tags = tags;
    m_tagPop->setTags(tags);
    refreshState();
}

void NewBoardSheet::closePopovers(bool immediate) {
    if (immediate) {
        m_colorPop->hide();
        m_locPop->hide();
        m_tagPop->hide();
        return;
    }
    m_colorPop->hide();
    m_locPop->closePopover();
    m_tagPop->closePopover();
}

void NewBoardSheet::openColorPopover() {
    closePopovers();
    m_colorPop->openAt(m_dots->moreRectIn(parentWidget()),
                       effectiveThemeConfig(m_spec.theme, m_spec.customBackground).background, isDarkMode());
}

void NewBoardSheet::onClosing() {
    closePopovers(false);
}

void NewBoardSheet::hideEvent(QHideEvent* event) {
    closePopovers(true);
    GlassSheet::hideEvent(event);
}

// Deja todo listo antes de abrir: la hoja entra como una foto ya terminada.
void NewBoardSheet::present(const HomePalette& pal, bool dark) {
    m_colorPop->setDark(dark);
    m_locPop->setDark(dark);
    m_tagPop->setDark(dark);
    m_rows->setVisible(!m_editStyleOnly);
    m_nameEdit->setEnabled(!m_editStyleOnly);
    setCardHeight(m_editStyleOnly ? kCardH - 24 : kCardH);
    refreshState();
    openSheet(pal, dark);
}

void NewBoardSheet::openCreate(const QString& folderRelativePath, const HomePalette& pal, bool dark) {
    m_editStyleOnly = false;
    m_editFilePath.clear();

    m_spec = NewDocumentSpec{};
    m_spec.kind = DocumentKind::Board;
    m_spec.format = PageFormat::Infinite;
    m_spec.customBackground = quickBoardColors().at(1);
    m_spec.theme = themeForPaper(m_spec.customBackground);
    m_spec.tpl = BackgroundTemplate::Grid;
    m_spec.templateScale = 1.0;
    m_spec.cover = CoverStyle{-1, 0, {}};
    m_spec.folderRelativePath = folderRelativePath;

    configureHeader(QStringLiteral("Nueva pizarra"), QStringLiteral("Crear"));
    m_nameEdit->clear();
    m_nameEdit->setPlaceholderText(nextUntitledName(QStringLiteral("Pizarra")));
    present(pal, dark);
}

void NewBoardSheet::openEditStyle(const NotebookMeta& meta, const HomePalette& pal, bool dark) {
    m_editStyleOnly = true;
    m_editFilePath = meta.path;

    m_spec = NewDocumentSpec{};
    m_spec.kind = DocumentKind::Board;
    m_spec.format = meta.pageFormat;
    m_spec.theme = meta.theme;
    m_spec.customBackground = meta.customBackground;
    m_spec.tpl = meta.tpl;
    m_spec.templateScale = std::clamp(meta.templateScale, 0.5, 2.0);

    configureHeader(QStringLiteral("Fondo y plantilla"), QStringLiteral("Guardar"));
    m_nameEdit->setText(meta.title.isEmpty() ? QFileInfo(meta.path).completeBaseName() : meta.title);
    present(pal, dark);
}

void NewBoardSheet::applyBackgroundColor(const QColor& color) {
    if (!color.isValid())
        return;
    m_spec.customBackground = color;
    m_spec.theme = themeForPaper(color);
    refreshState();
}

void NewBoardSheet::refreshState() {
    const QColor paper = effectiveThemeConfig(m_spec.theme, m_spec.customBackground).background;
    int quick = -1;
    for (int i = 0; i < quickBoardColors().size(); ++i)
        if (quickBoardColors().at(i).rgb() == paper.rgb())
            quick = i;
    m_dots->setMore(true, quick < 0 ? paper : QColor());
    m_dots->setCurrent(quick);
    m_templates->setPaper(paper);
    m_templates->setCurrent(m_spec.tpl);
    m_preview->setLook(paper, m_spec.tpl);
    m_rows->setValue(0, m_spec.folderRelativePath.isEmpty() ? QStringLiteral("Ninguna")
                                                            : m_spec.folderRelativePath.section(QLatin1Char('/'), -1));
    m_rows->setValue(1, tagSummary(m_tags, m_spec.tagIds));
}

void NewBoardSheet::onConfirmed() {
    if (m_editStyleOnly) {
        const QString path = m_editFilePath;
        const ThemeId th = m_spec.theme;
        const QColor bg = m_spec.customBackground;
        const BackgroundTemplate tpl = m_spec.tpl;
        const double sc = m_spec.templateScale;
        closeSheet(true);
        emit styleEditSubmitted(path, th, bg, tpl, sc);
        return;
    }
    const QString clean = LibraryStore::sanitizeBaseName(m_nameEdit->text());
    m_spec.title = clean.isEmpty() ? m_nameEdit->placeholderText() : clean;
    closeSheet(true);
    emit boardSubmitted(m_spec);
}

} // namespace finily
