#include "ui/home/NewFolderSheet.h"

#include "ui/DesignTokens.h"
#include "ui/home/LibraryObjects.h"
#include "ui/home/SheetWidgets.h"

#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

namespace finily {
namespace {

constexpr int kCardW = 500, kCardH = 652;
constexpr int kOptionsW = 460;

const QStringList& folderIcons() { // mismo orden que el índice guardado en la carpeta
    static const QStringList kIcons = {
        QString(), QStringLiteral("book"), QStringLiteral("shape"), QStringLiteral("sun"), QStringLiteral("star"),
        QStringLiteral("music"), QStringLiteral("flask"), QStringLiteral("code"), QStringLiteral("calc"),
        QStringLiteral("globe"), QStringLiteral("heart"), QStringLiteral("case"), QStringLiteral("pencil"),
        QStringLiteral("bolt"),
    };
    return kIcons;
}

} // namespace

class FolderPreview : public SheetPiece {
public:
    explicit FolderPreview(QWidget* parent) : SheetPiece(parent) { setFixedHeight(202); }
    void setLook(int colorIndex, int iconIndex) {
        m_colorIndex = colorIndex;
        m_iconIndex = iconIndex;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        begin(p);
        const qreal scale = 222.0 / libobj::folderRect({}).width();
        p.translate(width() / 2.0, 178.0);
        p.scale(scale, scale);
        libobj::paintFolder(p, QPointF(0, 0), m_colorIndex, m_iconIndex, 0.0);
    }

private:
    int m_colorIndex = 2;
    int m_iconIndex = 1;
};

NewFolderSheet::NewFolderSheet(QWidget* parent)
    : GlassSheet(parent) {
    setCardWidth(kCardW);
    setBodyMargins(20, 0, 6, 4);
    QVBoxLayout* col = nullptr;
    bodyLayout()->addWidget(makeSheetScroll(kOptionsW, cardWidget(), &col), 1);

    m_preview = new FolderPreview(nullptr);
    col->addWidget(m_preview);
    m_nameEdit = makeSheetName(QStringLiteral("Nombre de la carpeta"), nullptr);
    connect(m_nameEdit, &QLineEdit::returnPressed, this, [this] { onConfirmed(); });
    col->addWidget(m_nameEdit);

    col->addWidget(makeSheetLabel(QStringLiteral("Color"), nullptr));
    m_dots = new ColorDots;
    QVector<QColor> colors;
    for (int i = 0; i < LibraryStore::kCoverColorCount; ++i)
        colors.append(tokens::folderColor(i).body2);
    m_dots->setColors(colors, coverColorNames());
    connect(m_dots, &ColorDots::picked, this, [this](int i) {
        m_colorIndex = i;
        refreshState();
    });
    col->addWidget(m_dots);

    col->addWidget(makeSheetLabel(QStringLiteral("Icono"), nullptr));
    m_icons = new SymbolDots(folderIcons(), 7, kOptionsW);
    connect(m_icons, &SymbolDots::picked, this, [this](int i) {
        m_iconIndex = i;
        refreshState();
    });
    col->addWidget(m_icons);

    col->addSpacing(20);
    m_rows = new FormGroup;
    m_rows->addRow(QStringLiteral("Dentro de"));
    col->addWidget(m_rows);
    col->addStretch(1);

    // El menú de ubicación es hermano en HomeScreen.
    m_locPop = new LocationPopover(parent);
    connect(m_locPop, &LocationPopover::picked, this, [this](const QString& rel) {
        m_parentRelPath = rel;
        refreshState();
    });
    connect(m_rows, &FormGroup::rowClicked, this, [this](int row) {
        if (m_locPop->isVisible() && !m_locPop->isClosing()) {
            m_locPop->closePopover();
            return;
        }
        m_locPop->setEntries(locationEntries(m_folders, QStringLiteral("Carpetas")));
        m_locPop->setCurrent(m_parentRelPath);
        m_locPop->popup(m_rows->rowRectIn(parentWidget(), row));
    });
}

void NewFolderSheet::setFolders(const QVector<FolderMeta>& folders) {
    m_folders = folders;
}

void NewFolderSheet::refreshState() {
    m_preview->setLook(m_colorIndex, m_iconIndex);
    m_dots->setCurrent(m_colorIndex);
    m_icons->setCurrent(m_iconIndex);
    m_rows->setValue(0, m_parentRelPath.isEmpty() ? QStringLiteral("Carpetas")
                                                  : QString(m_parentRelPath).replace(QLatin1Char('/'), QStringLiteral(" › ")));
}

void NewFolderSheet::onClosing() {
    m_locPop->closePopover();
}

void NewFolderSheet::hideEvent(QHideEvent* event) {
    m_locPop->hide();
    GlassSheet::hideEvent(event);
}

// Deja todo listo antes de abrir: la hoja entra como una foto ya terminada.
void NewFolderSheet::present(const HomePalette& pal, bool dark) {
    m_locPop->setDark(dark);
    m_rows->setVisible(!m_editMode);
    setCardHeight(m_editMode ? kCardH - 70 : kCardH);
    refreshState();
    openSheet(pal, dark);
    m_nameEdit->setFocus();
    m_nameEdit->selectAll();
}

void NewFolderSheet::openCreate(const QString& parentRelativePath, const HomePalette& pal, bool dark) {
    m_editMode = false;
    m_parentRelPath = parentRelativePath;
    m_editRelPath.clear();
    m_colorIndex = 2; // Salvia por defecto
    m_iconIndex = 1;
    configureHeader(QStringLiteral("Nueva carpeta"), QStringLiteral("Crear"));
    m_nameEdit->setText(QStringLiteral("Nueva carpeta"));
    present(pal, dark);
}

void NewFolderSheet::openEdit(const FolderMeta& folder, const HomePalette& pal, bool dark) {
    m_editMode = true;
    m_editRelPath = folder.relativePath;
    m_parentRelPath.clear();
    m_colorIndex = std::clamp(folder.colorIndex, 0, LibraryStore::kCoverColorCount - 1);
    m_iconIndex = std::clamp(folder.iconIndex, 0, LibraryStore::kIconCount - 1);
    configureHeader(QStringLiteral("Editar carpeta"), QStringLiteral("Guardar"));
    m_nameEdit->setText(folder.name);
    present(pal, dark);
}

void NewFolderSheet::onConfirmed() {
    const QString clean = LibraryStore::sanitizeBaseName(m_nameEdit->text());
    const QString finalName = clean.isEmpty() ? QStringLiteral("Nueva carpeta") : clean;
    closeSheet(true);
    if (m_editMode)
        emit editSubmitted(m_editRelPath, finalName, m_colorIndex, m_iconIndex);
    else
        emit createSubmitted(m_parentRelPath, finalName, m_colorIndex, m_iconIndex);
}

} // namespace finily
