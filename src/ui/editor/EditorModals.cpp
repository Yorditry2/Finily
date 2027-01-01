#include "ui/editor/EditorModals.h"

#include "ui/FileDialogs.h"
#include "ui/ToolShortcuts.h"
#include "ui/home/HomePhoto.h"
#include "ui/home/HomeTheme.h"

#include "core/Utils.h"
#include "engine/LibraryStore.h"
#include "engine/MathOcrEngine.h"
#include "engine/OnnxRuntimeLoader.h"
#include "engine/PageTemplates.h"
#include "engine/UserTemplates.h"
#include "ui/CanvasWidget.h"
#include "ui/PointerLibrary.h"
#include "ui/UiIcons.h"
#include "ui/WacomPadListener.h"
#include "ui/editor/EditorBar.h"
#include "ui/editor/EditorChrome.h"
#include "ui/editor/EditorColorPopover.h"
#include "ui/home/SheetWidgets.h"

#include <QApplication>
#include <QFileInfo>
#include <QInputDevice>
#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniObject>
#endif
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTabletEvent>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>

namespace finily {

namespace {

// Lo que puede hacer un botón: las seis primeras son las del menú y el resto sale con «Más».
// Las que ya no se ofrecen siguen aquí para quien las tenía puestas.
struct ActionRow {
    TabletAction action;
    const char* name;
    const char* icon;
    bool offered = true;
};
constexpr ActionRow kActions[] = {
    {TabletAction::Undo, "Deshacer", "undo"},
    {TabletAction::Redo, "Rehacer", "redo"},
    {TabletAction::Eraser, "Borrador", "er"},
    {TabletAction::LastWriteTool, "Escribir", "pen"},
    {TabletAction::Lasso, "Lazo", "lasso"},
    {TabletAction::Hand, "Mover", "hand"},
    {TabletAction::Highlighter, "Resaltador", "hl"},
    {TabletAction::Select, "Seleccionar", "sel"},
    {TabletAction::Shapes, "Figuras", "shapes"},
    {TabletAction::Laser, "Láser", "laser"},
    {TabletAction::PrevPage, "Página anterior", "chevL"},
    {TabletAction::NextPage, "Página siguiente", "chevR"},
    {TabletAction::None, "Nada", "x"},
    {TabletAction::HoldEraser, "Borrar mientras se pulsa", "er", !shortcuts::kKeyboard},
    {TabletAction::Pen, "Lápiz", "pen", false},
    {TabletAction::Polyline, "Polilínea", "trazo", false},
    {TabletAction::RightClickMenu, "Clic derecho", "more", false},
};
constexpr int kMainActions = 6;

QString tabletActionName(TabletAction act) {
    for (const ActionRow& row : kActions)
        if (row.action == act)
            return QString::fromUtf8(row.name);
    return {};
}

// Del más usado al más vistoso.
constexpr std::array<PointerStyle, kPointerCount> kPointerOrder = {
    PointerStyle::Pencil, PointerStyle::Dot, PointerStyle::Ring, PointerStyle::Cross,
    PointerStyle::Target, PointerStyle::Halo, PointerStyle::Nib, PointerStyle::Arrow};

// El puntero propio de cada herramienta; `plain` es lo que se ve sin dibujo.
struct ToolPointerRow {
    const char* id;
    const char* title;
    CanvasWidget::PointerUse use;
    PointerStyle own;
    const char* plain;
    bool asWriting;
    QVector<int> styles() const {
        QVector<int> out{int(own)};
        if (plain)
            out.append(CanvasWidget::kPointerPlain);
        if (asWriting)
            out.append(CanvasWidget::kPointerAsWriting);
        return out;
    }
};
constexpr ToolPointerRow kToolPointers[] = {
    {"cursorMark", "Al resaltar", CanvasWidget::PointerUse::Mark, PointerStyle::Marker, nullptr, true},
    {"cursorShape", "Al hacer figuras", CanvasWidget::PointerUse::Shape, PointerStyle::Drafting, "Cruz fina", true},
    {"cursorErase", "Al borrar", CanvasWidget::PointerUse::Erase, PointerStyle::Rubber, "Solo círculo", false},
};

struct QuickPaper { const char* hex; const char* name; };
constexpr std::array<QuickPaper, 7> kQuickPapers = {{
    {"#ffffff", "Blanco"}, {"#f8f4e8", "Crema"}, {"#eff1f5", "Gris"}, {"#fbcfe8", "Rosa"},
    {"#16302a", "Verde pizarra"}, {"#1b2a4a", "Azul noche"}, {"#1a1b22", "Negro"}}};
struct QuickPattern { BackgroundTemplate tpl; const char* name; };
constexpr std::array<QuickPattern, 4> kQuickPatterns = {{
    {BackgroundTemplate::Grid, "Cuadrícula"}, {BackgroundTemplate::Dots, "Puntos"},
    {BackgroundTemplate::Ruled, "Rayas"}, {BackgroundTemplate::Blank, "Lisa"}}};
constexpr std::array<double, 3> kQuickScales = {0.75, 1.0, 1.5};
struct QuickSheet { PageFormat format; const char* name; };
const QVector<QuickSheet>& quickSheets() {
    static const QVector<QuickSheet> all = [] {
        QVector<QuickSheet> sheets;
        if (tabletUi()) // la que llena la pantalla
            sheets = {{PageFormat::Tablet, "Tableta"}, {PageFormat::TabletPortrait, "Tableta de pie"}};
        return sheets + QVector<QuickSheet>{
            {PageFormat::A4, "A4"}, {PageFormat::A4Landscape, "A4 horizontal"},
            {PageFormat::Letter, "Carta"}, {PageFormat::LetterLandscape, "Carta horizontal"},
            {PageFormat::A5, "A5"}, {PageFormat::A5Landscape, "A5 horizontal"}, {PageFormat::Slide16x9, "16:9"}};
    }();
    return all;
}

// Las plantillas de un cuaderno: las de Finily y, detrás, las propias.
QVector<UserTemplate> quickTemplates() {
    QVector<UserTemplate> all = {
        {BackgroundTemplate::Schedule, QStringLiteral("Horario")},
        {BackgroundTemplate::WeekPlan, QStringLiteral("Semana")},
        {BackgroundTemplate::CornellNotes, QStringLiteral("Cornell")},
        {BackgroundTemplate::ClassBoard, QStringLiteral("Pizarra del profe")},
        {BackgroundTemplate::TodoList, QStringLiteral("Pendientes")},
        {BackgroundTemplate::Flashcards, QStringLiteral("Fichas")},
        {BackgroundTemplate::Engineering, QStringLiteral("Milimetrado")},
        {BackgroundTemplate::Isometric, QStringLiteral("Isométrica")},
        {BackgroundTemplate::TwoColumn, QStringLiteral("Dos columnas")},
        {BackgroundTemplate::School, QStringLiteral("Escolar")}};
    for (UserTemplate& mine : userTemplates()) {
        if (mine.name.size() > 18)
            mine.name = mine.name.left(17) + QStringLiteral("…");
        all.append(mine);
    }
    return all;
}

// Una hoja en pequeño, centrada en `r` y con su forma.
void paintQuickSheet(QPainter& p, const QRectF& r, const QSizeF& form, const QColor& color, BackgroundTemplate tpl,
                     double gap, const QColor& edge) {
    QRectF box(QPointF(), form.scaled(r.size(), Qt::KeepAspectRatio));
    box.moveCenter(r.center());
    QPainterPath shape;
    shape.addRoundedRect(box, 10.0, 10.0);
    p.fillPath(shape, color);
    p.save();
    p.setClipPath(shape);
    paintPattern(p, shape.boundingRect(), tpl, gap, isDarkPaper(color));
    p.restore();
    p.setPen(QPen(edge, 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawPath(shape);
}

QColor quickPaper(const NewDocumentSpec& spec) {
    return effectiveThemeConfig(spec.theme, spec.customBackground).background;
}

} // namespace

// Lista de temas de Ajustes: icono en su cuadro de color y nombre.
class SettingsNav : public QWidget {
public:
    struct Entry {
        QString key;
        QString name;
        QString icon;
        QString pack;
    };

    explicit SettingsNav(QWidget* parent) : QWidget(parent) { setMouseTracking(true); }

    std::function<void(const QString& key)> onPick;

    void setEntries(const QVector<Entry>& entries, const QString& current, const EditorPalette& pal) {
        m_entries = entries;
        m_current = current;
        m_pal = pal;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const bool names = width() > 120;
        for (int i = 0; i < m_entries.size(); ++i) {
            const Entry& e = m_entries.at(i);
            const QRectF r = rowRect(i);
            if (e.key == m_current || i == m_hover) {
                p.setPen(Qt::NoPen);
                p.setBrush(e.key == m_current ? m_pal.fill2 : m_pal.hover);
                p.drawRoundedRect(r, 13.0, 13.0);
            }
            const QRectF tile(names ? r.left() + 14.0 : r.center().x() - 11.0, r.center().y() - 11.0, 22.0, 22.0);
            paintUiIcon(&p, tile, e.icon, m_pal.text, e.pack);
            if (!names)
                continue;
            p.setFont(editorFont(15.0, e.key == m_current ? QFont::DemiBold : QFont::Medium));
            p.setPen(m_pal.text);
            p.drawText(QRectF(tile.right() + 12.0, r.top(), r.right() - tile.right() - 16.0, r.height()),
                       Qt::AlignLeft | Qt::AlignVCenter, e.name);
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override { setHover(rowAt(e->position())); }
    void leaveEvent(QEvent*) override { setHover(-1); }
    void mousePressEvent(QMouseEvent* e) override { e->accept(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        const int i = rowAt(e->position());
        if (e->button() == Qt::LeftButton && i >= 0)
            onPick(QString(m_entries.at(i).key));
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    QRectF rowRect(int i) const { return QRectF(0.0, 4.0 + i * 48.0, width(), 46.0); }
    int rowAt(const QPointF& pos) const {
        const int i = int(std::floor((pos.y() - 4.0) / 48.0));
        return i >= 0 && i < m_entries.size() ? i : -1;
    }
    void setHover(int i) {
        if (i == m_hover)
            return;
        m_hover = i;
        setCursor(i >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }

    QVector<Entry> m_entries;
    QString m_current;
    EditorPalette m_pal;
    int m_hover = -1;
};

// ---------------- EditorSettingsModal ----------------

// La calculadora necesita un componente aparte (ONNX Runtime): sin él, encenderla no haría nada.
bool calculatorInstalled() {
#ifdef Q_OS_ANDROID
    return kMathOcrIncluded;
#else
    const QStringList libs = buildOrtLibraryCandidates();
    return std::any_of(libs.cbegin(), libs.cend(), [](const QString& path) {
        return QFileInfo(path).isAbsolute() && QFileInfo::exists(path);
    });
#endif
}

EditorSettingsModal::EditorSettingsModal(QWidget* parent)
    : EditorSheet(QSize(880, 620), QStringLiteral("Ajustes"), QStringLiteral("Listo"), false, parent) {
    m_nav = new SettingsNav(m_card);
    m_nav->onPick = [this](const QString& key) {
        m_section = key;
        m_button.clear();
        m_captureTool = -1;
        rebuild(false);
    };
    m_form = new EditorForm(m_card);
    m_backBtn = new EditorPillButton(QStringLiteral("Atrás"), false, m_card);
    m_backBtn->move(12, 12);
    m_backBtn->hide();
    connect(m_backBtn, &EditorPillButton::clicked, this, &EditorSettingsModal::goBack);
    connect(this, &EditorSheet::accepted, this, &EditorSheet::closeSheet);
    connect(m_form, &EditorForm::tapped, this, &EditorSettingsModal::onTapped);
    connect(m_form, &EditorForm::toggled, this, &EditorSettingsModal::onToggled);
    connect(m_form, &EditorForm::segmentPicked, this, &EditorSettingsModal::onPicked);
    connect(m_form, &EditorForm::slid, this, [this](const QString& id, double value) {
        if (m_canvas && id == QLatin1String("cursorSize"))
            m_canvas->setCursorSize(int(std::lround(value)));
        rebuild();
    });
    connect(m_form, &EditorForm::edited, this, [this](const QString& id, const QString& text) {
        if (id != QLatin1String("markText"))
            return;
        Watermark mark = watermark();
        mark.text = text.left(60);
        changeWatermark(mark);
    });
    m_menu = new EditorDropdownMenu(this);
    m_colors = new EditorColorPopover(m_card);
    m_colors->setDropperVisible(false); // aquí no hay hoja de donde copiar
    connect(m_colors, &EditorColorPopover::colorPicked, this, &EditorSettingsModal::setQuickPaper);
    connect(m_colors, &EditorColorPopover::finished, m_colors, &QWidget::hide);
    // Un toque fuera del selector solo lo cierra.
    for (QWidget* w : {static_cast<QWidget*>(m_form), static_cast<QWidget*>(m_nav), static_cast<QWidget*>(m_card)})
        w->installEventFilter(this);
}

void EditorSettingsModal::showEvent(QShowEvent* event) {
    EditorSheet::showEvent(event);
    qApp->installEventFilter(this); // para oír los botones del lápiz esté donde esté
}

bool EditorSettingsModal::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::TabletPress || event->type() == QEvent::TabletMove) {
        const auto* pen = static_cast<QTabletEvent*>(event);
        const Qt::MouseButtons down = pen->buttons() | pen->button();
        const Qt::MouseButtons fresh = down & ~m_penButtons;
        m_penButtons = down;
        const bool swapped = m_canvas && m_canvas->swapPenButtons();
        const bool eraser = pen->pointerType() == QPointingDevice::PointerType::Eraser;
        if (eraser && !penButtonSeen(QStringLiteral("eraserTip")))
            pressedButton(QStringLiteral("eraserTip"));
        if (fresh.testFlag(Qt::RightButton))
            pressedButton(swapped ? QStringLiteral("lower") : QStringLiteral("upper"));
        else if (fresh.testFlag(Qt::MiddleButton))
            pressedButton(swapped ? QStringLiteral("upper") : QStringLiteral("lower"));
    } else if (event->type() == QEvent::TabletRelease) {
        m_penButtons = static_cast<QTabletEvent*>(event)->buttons();
    }
    if (watched != m_form && watched != m_nav && watched != m_card)
        return EditorSheet::eventFilter(watched, event);
    if (event->type() == QEvent::MouseButtonPress && m_colors->isVisible() && watched != m_colors) {
        m_colors->hide();
        event->accept();
        return true;
    }
    return EditorSheet::eventFilter(watched, event);
}

void EditorSettingsModal::onPicked(const QString& id, int index) {
    if (id == QLatin1String("quickPaper")) {
        if (index == int(kQuickPapers.size())) {
            pickQuickPaper();
            return;
        }
        setQuickPaper(QColor(QLatin1String(kQuickPapers[size_t(index)].hex)));
        goBack();
        return;
    } else if (id == QLatin1String("quickKind")) {
        LibraryStore::setQuickNoteFormat(index == 0 ? PageFormat::Infinite : quickSheets().first().format);
    } else if (id == QLatin1String("quickFormat")) {
        LibraryStore::setQuickNoteFormat(quickSheets().at(index).format);
        goBack();
        return;
    } else if (id == QLatin1String("quickTemplate")) {
        const NewDocumentSpec now = LibraryStore::quickNoteSpec();
        LibraryStore::setQuickNoteStyle(quickPaper(now), quickTemplates().at(index).tpl, now.templateScale);
        LibraryStore::setQuickNoteFollowsLast(false);
        goBack();
        return;
    } else if (id == QLatin1String("quickTpl") || id == QLatin1String("quickScale")) {
        const NewDocumentSpec now = LibraryStore::quickNoteSpec();
        const bool tpl = id == QLatin1String("quickTpl");
        LibraryStore::setQuickNoteStyle(quickPaper(now), tpl ? kQuickPatterns[size_t(index)].tpl : now.tpl,
                                        tpl ? now.templateScale : kQuickScales[size_t(index)]);
        LibraryStore::setQuickNoteFollowsLast(false);
        if (tpl) {
            goBack();
            return;
        }
    } else if (id == QLatin1String("markPlace") || id == QLatin1String("markStrength")) {
        Watermark mark = watermark();
        (id == QLatin1String("markPlace") ? mark.place : mark.strength) = index;
        changeWatermark(mark);
    } else if (id == QLatin1String("calcFormat")) {
        writeAppSetting(QStringLiteral("ink/smartCalcFraction"), index == 0);
    } else if (id == QLatin1String("theme")) {
        saveThemeMode(std::clamp(index, 0, 1));
        emit themeModeChanged(std::clamp(index, 0, 1));
    } else if (id == QLatin1String("photo")) {
        if (index == 1) {
            homephoto::remove();
        } else {
            const QString file = files::open(this, QStringLiteral("Imagen de fondo"),
                                             QStandardPaths::writableLocation(QStandardPaths::PicturesLocation),
                                             QStringLiteral("Imágenes (*.png *.jpg *.jpeg *.webp *.bmp)"));
            if (file.isEmpty())
                return;
            if (!homephoto::choose(file)) {
                emit message(QStringLiteral("No se pudo abrir esa imagen"));
                return;
            }
        }
        emit themeModeChanged(savedThemeMode()); // cambian los colores de Inicio
    } else if (id == QLatin1String("openDocs")) {
        emit openDocsModeChanged(std::clamp(index, 0, 1));
    } else if (id == QLatin1String("notePlacement")) {
        CanvasWidget::setNotePlacement(NotePlacement(index));
    } else if (id == QLatin1String("barSeat")) {
        EditorBar::setFixed(index == 0);
        emit barsChanged();
    } else if (id == QLatin1String("barSize")) {
        EditorBar::setSizeIndex(index);
        emit barsChanged();
    } else if (id == QLatin1String("penButtons")) {
        m_chosen = index == 1 ? QStringLiteral("upper") : QStringLiteral("lower");
    } else if (id == QLatin1String("padButtons")) {
        m_chosen = QStringLiteral("pad%1").arg(index);
    } else if (!m_canvas) {
        return;
    } else if (id == QLatin1String("rest")) {
        SmartGuideOptions options = m_canvas->smartGuideOptions();
        options.restOnShapes = index > 0;
        options.restStrength = std::max(0, index - 1);
        m_canvas->setSmartGuideOptions(options);
    } else if (id == QLatin1String("cursor")) {
        m_canvas->setCursorStyle(int(kPointerOrder[size_t(index)]));
    } else if (const auto own = std::find_if(std::begin(kToolPointers), std::end(kToolPointers),
                                             [&](const ToolPointerRow& r) { return id == QLatin1String(r.id); });
               own != std::end(kToolPointers)) {
        m_canvas->setToolPointer(own->use, own->styles().value(index));
    } else if (id == QLatin1String("smooth")) {
        m_canvas->setStabilizer(kStabilizerPresetValues[size_t(index)]);
    }
    rebuild();
}

void EditorSettingsModal::setQuickPaper(const QColor& color) {
    const NewDocumentSpec now = LibraryStore::quickNoteSpec();
    LibraryStore::setQuickNoteStyle(color, now.tpl, now.templateScale);
    LibraryStore::setQuickNoteFollowsLast(false);
    rebuild();
}

void EditorSettingsModal::pickQuickPaper() {
    const HomeLook look(m_atHome);
    m_colors->applyEditorTheme(m_dark);
    m_colors->setPaletteMode(false);
    m_colors->setColor(quickPaper(LibraryStore::quickNoteSpec()));
    m_colors->move((m_card->width() - m_colors->width()) / 2, (m_card->height() - m_colors->height()) / 2);
    m_colors->show();
    m_colors->raise();
}

void EditorSettingsModal::applyEditorTheme(bool dark) {
    const HomeLook look(m_atHome);
    EditorSheet::applyEditorTheme(dark);
    m_form->applyEditorTheme(dark);
    m_backBtn->applyEditorTheme(dark);
    rebuild();
}

void EditorSettingsModal::layoutBody(const QRect& body) {
    const int nav = body.width() >= 700 ? 216 : 50; // sin sitio, solo los iconos
    m_nav->setGeometry(body.left() + 14, body.top(), nav, body.height());
    const int left = 14 + nav + 22;
    m_form->setGeometry(body.left() + left, body.top(), body.width() - left, body.height());
}

void EditorSettingsModal::openSection(const QString& section) {
    m_section = section;
    m_captureTool = -1;
    m_button.clear();
    m_chosen.clear();
    m_padButtons = WacomPadListener::buttonCount();
    rebuild(false);
    openSheet();
}

void EditorSettingsModal::syncFromCanvas(CanvasWidget* canvas) {
    m_canvas = canvas;
}

bool EditorSettingsModal::goBack() {
    if (m_menu->isVisible()) {
        m_menu->hide();
        return true;
    }
    if (m_colors->isVisible()) {
        m_colors->hide();
        return true;
    }
    if (m_button.isEmpty())
        return false;
    m_button.clear();
    rebuild(false);
    return true;
}

TabletAction EditorSettingsModal::buttonAction(const QString& button) const {
    if (button.startsWith(QLatin1String("pad")))
        return padButtonAction(button.mid(3).toInt());
    if (!m_canvas)
        return TabletAction::None;
    return button == QLatin1String("upper") ? m_canvas->stylusUpperAction() : m_canvas->stylusLowerAction();
}

QString EditorSettingsModal::chosenButton() const {
    if (!shortcuts::kKeyboard)
        return QStringLiteral("lower");
    if (!m_chosen.isEmpty())
        return m_chosen;
    if (m_padButtons > 0)
        return QStringLiteral("pad0");
    for (const char* button : {"lower", "upper"})
        if (penButtonSeen(QString::fromLatin1(button)))
            return QString::fromLatin1(button);
    return {};
}

void EditorSettingsModal::pressedButton(const QString& button) {
    const bool pad = button.startsWith(QLatin1String("pad"));
    if (pad)
        m_padButtons = std::max(m_padButtons, button.mid(3).toInt() + 1);
    else
        notePenButton(button);
    if (!isVisible() || m_section != QLatin1String("lapiz"))
        return;
    m_menu->hide();
    if (button != QLatin1String("eraserTip"))
        m_chosen = button;
    rebuild();
}

void EditorSettingsModal::setButtonAction(const QString& button, TabletAction action) {
    if (button.startsWith(QLatin1String("pad")))
        writeAppSetting(QStringLiteral("tablet/padButton%1").arg(button.mid(3)), int(action));
    else if (m_canvas && button == QLatin1String("upper"))
        m_canvas->setStylusUpperAction(action);
    else if (m_canvas)
        m_canvas->setStylusLowerAction(action);
}

void EditorSettingsModal::openActionMenu(bool others) {
    const HomeLook look(m_atHome);
    const QString button = chosenButton();
    const TabletAction now = buttonAction(button);
    constexpr int kMore = -1;
    QVector<EditorDropdownItem> items;
    for (int i = 0; i < int(std::size(kActions)); ++i) {
        const ActionRow& row = kActions[i];
        const bool current = row.action == now;
        const bool main = i < kMainActions;
        if (others ? main : !main && !current) // «Más» trae solo las otras
            continue;
        if (!current && !row.offered)
            continue;
        EditorDropdownItem item;
        item.id = int(row.action);
        item.label = QString::fromUtf8(row.name);
        item.iconName = QString::fromLatin1(row.icon);
        item.checked = current;
        items.append(item);
    }
    if (!others) {
        EditorDropdownItem more;
        more.id = kMore;
        more.label = QStringLiteral("Más");
        more.iconName = QStringLiteral("more");
        more.separatorBefore = true;
        items.append(more);
    }
    const QRect row = m_form->rowRect(QStringLiteral("action")).translated(0.0, -m_form->offset()).toRect();
    const QRect value(m_form->mapTo(this, QPoint(row.right() - 236, row.top())), QSize(236, row.height() - 12));
    m_menu->applyEditorTheme(m_dark);
    m_menu->openMenu(items, value, size(), [this, button](int id) {
        if (id == kMore) {
            openActionMenu(true);
            return;
        }
        setButtonAction(button, TabletAction(id));
        rebuild();
    });
}

QVector<EditorFormRow> EditorSettingsModal::sectionRows() const {
    using Row = EditorFormRow;
    QVector<Row> rows;
    const auto title = [&](const QString& text) { rows.append({Row::Title, {}, text}); };
    const auto note = [&](const QString& text) { rows.append({Row::Note, {}, text}); };
    const auto toggle = [&](const QString& id, const QString& text, bool on) {
        Row row{Row::Switch, id, text};
        row.on = on;
        rows.append(row);
    };
    const auto check = [&](const QString& id, const QString& text, bool on) {
        Row row{Row::Check, id, text};
        row.on = on;
        rows.append(row);
    };
    const auto segments = [&](const QString& id, const QString& text, const QStringList& options, int index) {
        Row row{Row::Segments, id, text};
        row.options = options;
        row.index = index;
        rows.append(row);
    };

    if (m_button.startsWith(QLatin1String("quick"))) {
        const NewDocumentSpec quick = LibraryStore::quickNoteSpec();
        const QColor paper = quickPaper(quick);
        const double gap = 9.0 * quick.templateScale;
        if (m_button == QLatin1String("quickSheets")) {
            Row sheets{Row::Tiles, QStringLiteral("quickFormat")};
            for (int i = 0; i < int(quickSheets().size()); ++i) {
                sheets.options.append(QString::fromUtf8(quickSheets().at(i).name));
                if (quickSheets().at(i).format == quick.format)
                    sheets.index = i;
            }
            sheets.tile = [quick, paper, gap](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
                paintQuickSheet(p, r, sheetRectForPageFormat(quickSheets().at(i).format).size(), paper, quick.tpl, gap, pal.sep);
            };
            rows.append(sheets);
        } else if (m_button == QLatin1String("quickColors")) {
            Row papers{Row::Tiles, QStringLiteral("quickPaper")};
            papers.index = int(kQuickPapers.size());
            for (int i = 0; i < int(kQuickPapers.size()); ++i) {
                papers.options.append(QString::fromUtf8(kQuickPapers[size_t(i)].name));
                if (QColor(QLatin1String(kQuickPapers[size_t(i)].hex)).rgb() == paper.rgb())
                    papers.index = i;
            }
            papers.options.append(QStringLiteral("Otro"));
            const bool other = papers.index == int(kQuickPapers.size());
            papers.tile = [paper, other](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
                const bool last = i == int(kQuickPapers.size());
                const QColor color = !last ? QColor(QLatin1String(kQuickPapers[size_t(i)].hex)) : other ? paper : pal.card;
                paintQuickSheet(p, r, {1.0, 1.0}, color, BackgroundTemplate::Blank, 0.0, pal.sep);
                if (last && !other)
                    paintUiIcon(&p, QRectF(r.center() - QPointF(9.0, 9.0), QSizeF(18.0, 18.0)), QStringLiteral("plus"), pal.text2);
            };
            rows.append(papers);
        } else {
            title(QStringLiteral("Trama"));
            Row patterns{Row::Tiles, QStringLiteral("quickTpl")};
            patterns.index = -1; // con una plantilla no hay trama elegida
            for (int i = 0; i < int(kQuickPatterns.size()); ++i) {
                patterns.options.append(QString::fromUtf8(kQuickPatterns[size_t(i)].name));
                if (kQuickPatterns[size_t(i)].tpl == quick.tpl)
                    patterns.index = i;
            }
            patterns.tile = [paper, gap](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
                paintQuickSheet(p, r, {1.0, 1.0}, paper, kQuickPatterns[size_t(i)].tpl, gap, pal.sep);
            };
            rows.append(patterns);
            if (quick.tpl != BackgroundTemplate::Blank && !isPageTemplate(quick.tpl)) {
                rows.append(Row{Row::Gap});
                segments(QStringLiteral("quickScale"), QStringLiteral("Separación"),
                         {QStringLiteral("Poca"), QStringLiteral("Normal"), QStringLiteral("Mucha")},
                         quick.templateScale < 0.9 ? 0 : quick.templateScale > 1.2 ? 2 : 1);
            }
            if (quick.format == PageFormat::Infinite) // las demás necesitan una hoja
                return rows;
            title(QStringLiteral("Plantillas"));
            const QVector<UserTemplate> all = quickTemplates();
            Row row{Row::Tiles, QStringLiteral("quickTemplate")};
            row.index = -1;
            for (int i = 0; i < all.size(); ++i) {
                row.options.append(all.at(i).name);
                if (all.at(i).tpl == quick.tpl)
                    row.index = i;
            }
            row.tile = [all, paper](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
                paintQuickSheet(p, r, {1.0, 1.0}, paper, all.at(i).tpl, 9.0, pal.sep);
            };
            rows.append(row);
        }
        return rows;
    }
    if (m_section == QLatin1String("lapiz")) {
        const QString chosen = chosenButton();
        const auto pick = [&](const QString& text) {
            rows.append({Row::Pick, QStringLiteral("action"), text, tabletActionName(buttonAction(chosen))});
        };
        const auto smooth = [&] {
            segments(QStringLiteral("smooth"), QStringLiteral("Suavizar el trazo"), {QStringLiteral("Poco"), QStringLiteral("Normal"), QStringLiteral("Mucho")},
                     m_canvas ? stabilizerPresetIndex(m_canvas->stabilizer()) : 1);
        };
#ifdef Q_OS_ANDROID
        smooth();
        rows.append(Row{Row::Gap});
        pick(QStringLiteral("Botón del lápiz"));
        toggle(QStringLiteral("palm"), QStringLiteral("Solo escribe el lápiz"), m_canvas && m_canvas->palmRejectionEnabled());
        note(QStringLiteral("Con esto apagado también puedes dibujar con el dedo."));
        title(QStringLiteral("Con los dedos"));
        static constexpr const char* kGestures[][2] = {
            {"Mover la hoja", "Un dedo"}, {"Acercar o alejar", "Pellizco"},
            {"Deshacer", "Toque con dos dedos"}, {"Rehacer", "Toque con tres dedos"}, {"Abrir el menú", "Un dedo quieto"}};
        for (const auto& gesture : kGestures)
            rows.append({Row::Info, {}, QString::fromUtf8(gesture[0]), QString::fromUtf8(gesture[1])});
#else
        // Solo números: cada tableta tiene sus botones en otro sitio, y el que se aprieta se pone azul.
        const auto numbers = [&](const char* id, const QString& text, int count, int index) {
            Row row{Row::Numbers, QString::fromLatin1(id), text};
            for (int i = 1; i <= count; ++i)
                row.options.append(QString::number(i));
            row.index = index;
            rows.append(row);
        };
        const bool pad = chosen.startsWith(QLatin1String("pad"));
        const int padIndex = pad ? chosen.mid(3).toInt() : -1;
        const int penIndex = pad || chosen.isEmpty() ? -1 : int(chosen == QLatin1String("upper"));
        const int penButtons = penButtonSeen(QStringLiteral("upper")) ? 2 : int(penButtonSeen(QStringLiteral("lower")));
        if (penButtons > 0)
            numbers("penButtons", QStringLiteral("Lápiz"), penButtons, penIndex);
        if (m_padButtons > 0)
            numbers("padButtons", QStringLiteral("Tableta"), m_padButtons, padIndex);
        if (!chosen.isEmpty())
            pick(pad ? QStringLiteral("Tableta, botón %1").arg(padIndex + 1) : QStringLiteral("Lápiz, botón %1").arg(penIndex + 1));
        if (penButtonSeen(QStringLiteral("eraserTip")))
            toggle(QStringLiteral("eraserTip"), QStringLiteral("Borrar con la goma del lápiz"), m_canvas && m_canvas->stylusEraserTipEnabled());
        if (penButtons == 0)
            note(QStringLiteral("Acerca el lápiz y aprieta su botón para que salga aquí."));
        rows.append(Row{Row::Gap});
        smooth();
        const auto devices = QInputDevice::devices();
        if (std::any_of(devices.cbegin(), devices.cend(), [](const QInputDevice* d) { return d->type() == QInputDevice::DeviceType::TouchScreen; })) {
            title(QStringLiteral("Pantalla táctil"));
            toggle(QStringLiteral("palm"), QStringLiteral("Ignorar la palma"), m_canvas && m_canvas->palmRejectionEnabled());
        }
#endif
    } else if (m_section == QLatin1String("guias")) {
        const SmartGuideOptions guides = m_canvas ? m_canvas->smartGuideOptions() : SmartGuideOptions{};
        title(QStringLiteral("Al dibujar"));
        toggle(QStringLiteral("hold"), QStringLiteral("Figura perfecta al mantener"), m_canvas && m_canvas->holdToShapeEnabled());
        note(QStringLiteral("Deja quieto el lápiz al final y tu trazo se vuelve recta, círculo, triángulo o cuadrado."));
        title(QStringLiteral("Al trazar una línea"));
        toggle(QStringLiteral("guideOrtho"), QStringLiteral("Enderezar"), guides.enabled && guides.orthoPerpGuides);
        note(QStringLiteral("Si casi está recta, queda horizontal, vertical o a 45°."));
        toggle(QStringLiteral("guideParallel"), QStringLiteral("Paralelas y perpendiculares"), guides.enabled && guides.parallelGuides);
        note(QStringLiteral("Sigue la inclinación de otra línea que ya esté en la hoja."));
        title(QStringLiteral("Al mover o cambiar de tamaño"));
        toggle(QStringLiteral("guideAlign"), QStringLiteral("Alinear con lo demás"), guides.enabled && guides.alignXY);
        toggle(QStringLiteral("guidePoints"), QStringLiteral("Pegarse a puntas y centros"), guides.enabled && guides.snapKeyPoints);
        rows.append(Row{Row::Gap});
        segments(QStringLiteral("rest"), QStringLiteral("Apoyar en otra figura"),
                 {QStringLiteral("No"), QStringLiteral("Suave"), QStringLiteral("Normal"), QStringLiteral("Fuerte")},
                 guides.restOnShapes ? guides.restStrength + 1 : 0);
        note(QStringLiteral("La figura que mueves se pega al lado de otra y toma su inclinación."));
        if (shortcuts::kKeyboard)
            note(QStringLiteral("Mantén Alt para mover sin guías un momento."));
    } else if (m_section == QLatin1String("puntero") && m_canvas) {
        title(QStringLiteral("Al escribir"));
        Row row{Row::Tiles, QStringLiteral("cursor")};
        const QColor ink = inkOnPanel(m_canvas->inkColor(), m_pal);
        for (const PointerStyle style : kPointerOrder)
            row.options.append(pointerName(style));
        row.index = int(std::find(kPointerOrder.begin(), kPointerOrder.end(), PointerStyle(m_canvas->cursorStyle())) - kPointerOrder.begin());
        row.tile = [ink, dark = m_dark](QPainter& p, const QRectF& r, int i, const EditorPalette&) {
            const PointerStyle style = kPointerOrder[size_t(i)];
            const bool corner = style == PointerStyle::Pencil || style == PointerStyle::Nib || style == PointerStyle::Arrow;
            p.translate(r.center() - (corner ? QPointF(style == PointerStyle::Arrow ? 8.0 : 11.0, 11.0) : QPointF()));
            p.scale(1.15, 1.15);
            paintPointer(p, style, ink, dark);
        };
        rows.append(row);
        rows.append(Row{Row::Gap});
        Row size{Row::Slider, QStringLiteral("cursorSize"), QStringLiteral("Tamaño")};
        size.min = CanvasWidget::kCursorMinPercent;
        size.max = CanvasWidget::kCursorMaxPercent;
        size.step = 5.0;
        size.index = m_canvas->cursorSize();
        size.value = QStringLiteral("%1 %").arg(size.index);
        rows.append(size);
        note(QStringLiteral("Vale para todos los punteros. Siempre del color que uses."));
        if (!tabletUi()) {
            for (const ToolPointerRow& own : kToolPointers) {
                title(QString::fromUtf8(own.title));
                const QVector<int> styles = own.styles();
                Row tiles{Row::Tiles, QLatin1String(own.id)};
                for (const int style : styles)
                    tiles.options.append(style >= 0 ? pointerName(PointerStyle(style))
                                         : style == CanvasWidget::kPointerPlain ? QString::fromUtf8(own.plain)
                                                                                : QStringLiteral("Como al escribir"));
                tiles.index = int(styles.indexOf(m_canvas->toolPointer(own.use)));
                tiles.tile = [styles, ink, dark = m_dark, writing = PointerStyle(m_canvas->cursorStyle()),
                              erasing = own.use == CanvasWidget::PointerUse::Erase](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
                    const int style = styles[i];
                    p.translate(r.center());
                    if (erasing || style == CanvasWidget::kPointerPlain) {
                        p.setPen(QPen(erasing ? pal.accent : pal.text, 1.3));
                        p.setBrush(Qt::NoBrush);
                        if (erasing) {
                            p.drawEllipse(QPointF(), 11.0, 11.0);
                        } else {
                            p.drawLine(QPointF(-9, 0), QPointF(9, 0));
                            p.drawLine(QPointF(0, -9), QPointF(0, 9));
                        }
                        if (style == CanvasWidget::kPointerPlain)
                            return;
                    }
                    const PointerStyle shown = style >= 0 ? PointerStyle(style) : writing;
                    p.translate(shown == PointerStyle::Marker ? QPointF(-9, 9)
                                : shown == PointerStyle::Drafting ? QPointF(-20, -19)
                                : shown == PointerStyle::Arrow ? QPointF(-8, -11)
                                : shown == PointerStyle::Pencil || shown == PointerStyle::Nib ? QPointF(-11, -11) : QPointF());
                    paintPointer(p, shown, ink, dark);
                };
                rows.append(tiles);
            }
        }
        if (tabletUi()) {
            rows.append(Row{Row::Gap});
            toggle(QStringLiteral("tabletPointer"), QStringLiteral("Mostrar puntero al escribir"),
                   m_canvas->tabletPointerVisible());
        } else {
            rows.append(Row{Row::Gap});
            toggle(QStringLiteral("desktopPointer"), QStringLiteral("Usar punteros con dibujo"),
                   m_canvas->desktopPointerVisible());
            note(QStringLiteral("Apagado, se ve una cruz fina en todas las herramientas."));
        }
        if (tabletUi()) {
            rows.append(Row{Row::Gap});
            title(QStringLiteral("Modo enfoque"));
            rows.append({Row::Action, QStringLiteral("present"), QStringLiteral("Iniciar modo enfoque")});
            note(tabletUi()
                     ? QStringLiteral("Oculta las barras en la tableta mostrando solo tu hoja y el puntero adaptado a cada herramienta.")
                     : QStringLiteral("Oculta las barras para presentar solo la hoja y el puntero adaptado a cada herramienta (F5)."));
        }
    } else if (m_section == QLatin1String("rapida")) {
        const NewDocumentSpec quick = LibraryStore::quickNoteSpec();
        const QColor paper = quickPaper(quick);
        const bool notebook = quick.format != PageFormat::Infinite;
        Row preview{Row::Picture}; // así nacerá
        preview.tile = [quick, paper, notebook](QPainter& p, const QRectF& r, int, const EditorPalette& pal) {
            p.setPen(Qt::NoPen);
            p.setBrush(pal.subtle);
            p.drawRoundedRect(r, 18.0, 18.0);
            paintQuickSheet(p, r.adjusted(20.0, 18.0, -20.0, -18.0),
                            notebook ? sheetRectForPageFormat(quick.format).size() : QSizeF(16.0, 9.0), paper, quick.tpl,
                            12.0 * quick.templateScale, pal.sep);
        };
        rows.append(preview);
        rows.append(Row{Row::Gap});
        segments(QStringLiteral("quickKind"), {}, {QStringLiteral("Pizarra"), QStringLiteral("Cuaderno")}, notebook);
        rows.append(Row{Row::Gap});
        if (notebook) {
            const auto sheet = std::find_if(quickSheets().cbegin(), quickSheets().cend(),
                                            [&](const QuickSheet& s) { return s.format == quick.format; });
            rows.append({Row::Link, QStringLiteral("quickSheets"), QStringLiteral("Tamaño"),
                         sheet == quickSheets().cend() ? QString() : QString::fromUtf8(sheet->name)});
        }
        const bool last = LibraryStore::quickNoteFollowsLast();
        toggle(QStringLiteral("quickLast"), QStringLiteral("Mismo papel que la última vez"), last);
        if (!last) { // elegirlo a mano solo hace falta entonces
            const auto color = std::find_if(kQuickPapers.begin(), kQuickPapers.end(), [&](const QuickPaper& option) {
                return QColor(QLatin1String(option.hex)).rgb() == paper.rgb();
            });
            rows.append({Row::Link, QStringLiteral("quickColors"), QStringLiteral("Color"),
                         color == kQuickPapers.end() ? QStringLiteral("Otro") : QString::fromUtf8(color->name)});
            QString name;
            for (const QuickPattern& option : kQuickPatterns)
                if (option.tpl == quick.tpl)
                    name = QString::fromUtf8(option.name);
            for (const UserTemplate& option : quickTemplates())
                if (option.tpl == quick.tpl)
                    name = option.name;
            rows.append({Row::Link, QStringLiteral("quickTemplates"), notebook ? QStringLiteral("Plantilla") : QStringLiteral("Trama"), name});
        }
    } else if (m_section == QLatin1String("apariencia")) {
        const bool pc = !tabletUi();
        title(pc ? QStringLiteral("Colores") : QStringLiteral("Tema"));
        segments(QStringLiteral("theme"), QStringLiteral("Modo"), {QStringLiteral("Claro"), QStringLiteral("Oscuro")}, savedThemeMode());
        if (pc) {
            Row photo{Row::Photo, QStringLiteral("photo"), QStringLiteral("Imagen de fondo")};
            photo.on = homephoto::exists();
            photo.picture = homephoto::thumbnail();
            rows.append(photo);
            note(QStringLiteral("Se ve en Inicio. Los botones toman el color de tu imagen."));
        }
        title(QStringLiteral("Barra de abajo"));
        const QStringList sizes{QStringLiteral("Pequeña"), QStringLiteral("Normal"), QStringLiteral("Grande")};
        if (pc)
            segments(QStringLiteral("barSize"), QStringLiteral("Tamaño"), sizes, EditorBar::sizeIndex());
        toggle(QStringLiteral("dimBars"), QStringLiteral("Atenuar cuando no la uses"), EditorBar::dimsWhenIdle());
        if (tabletUi()) {
            title(QStringLiteral("Barras"));
            segments(QStringLiteral("barSize"), QStringLiteral("Tamaño"), sizes, EditorBar::sizeIndex());
            segments(QStringLiteral("barSeat"), QStringLiteral("Barras"), {QStringLiteral("Fijas"), QStringLiteral("Flotantes")},
                     EditorBar::isFixed() ? 0 : 1);
            toggle(QStringLiteral("moveBars"), QStringLiteral("Mover con el dedo"), !EditorBar::isLocked());
            toggle(QStringLiteral("hideTop"), QStringLiteral("Esconder la de arriba"),
                   readAppSetting(QStringLiteral("toolbar/topHidden"), false).toBool());
            note(QStringLiteral("También se esconde deslizándola hacia arriba. Para que vuelva, desliza la línea hacia abajo."));
            rows.append(Row{Row::Gap});
            title(QStringLiteral("Pantalla de Android"));
            toggle(QStringLiteral("androidImmersive"), QStringLiteral("Ocultar barras de Android"),
                   readAppSetting(QStringLiteral("android/immersiveBars"), false).toBool());
            toggle(QStringLiteral("androidPinScreen"), QStringLiteral("Bloquear salida accidental (fijar app)"),
                   readAppSetting(QStringLiteral("android/lockTask"), false).toBool());
            note(QStringLiteral("Fijar app bloquea la barra de notificaciones y gestos de salida hasta que desactives esta opción."));
        }
        title(QStringLiteral("Documentos abiertos"));
        segments(QStringLiteral("openDocs"), QStringLiteral("Mostrar arriba"),
                 {QStringLiteral("Solo el actual"), QStringLiteral("Todos")},
                 std::clamp(readAppSetting(QStringLiteral("toolbar/openDocsMode"), 0).toInt(), 0, 1));
        note(shortcuts::kKeyboard ? QStringLiteral("Con «Solo el actual», toca el nombre para cambiar de documento. Con doble clic le pones otro nombre.")
                                  : QStringLiteral("Con «Solo el actual», toca el nombre para cambiar de documento. Con dos toques le pones otro nombre."));
    } else if (m_section == QLatin1String("marca")) {
        const Watermark mark = watermark();
        title(QStringLiteral("Marca de agua"));
        toggle(QStringLiteral("markOn"), QStringLiteral("Poner mi marca"), mark.on);
        if (mark.on) {
            Row text{Row::Field, QStringLiteral("markText"), QStringLiteral("Texto")};
            text.value = mark.text;
            text.hint = QStringLiteral("Tu nombre o el de tu academia");
            rows.append(text);
            segments(QStringLiteral("markPlace"), QStringLiteral("Dónde"), {QStringLiteral("Esquina"), QStringLiteral("Toda la hoja")}, mark.place);
            segments(QStringLiteral("markStrength"), QStringLiteral("Se nota"),
                     {QStringLiteral("Poco"), QStringLiteral("Normal"), QStringLiteral("Mucho")}, mark.strength);
            Row look{Row::Picture, QStringLiteral("markLook")};
            // Sobre su propia hoja, con lo que tenga escrito: así se ve si estorba.
            look.tile = [canvas = m_canvas, page = QPixmap()](QPainter& p, const QRectF& r, int, const EditorPalette& pal) mutable {
                const QRectF world = canvas ? canvas->settledSheetWorldRect() : QRectF();
                QRectF sheet(QPointF(), (world.isEmpty() ? QSizeF(16.0, 9.0) : world.size()).scaled(r.size() - QSizeF(28.0, 28.0), Qt::KeepAspectRatio));
                sheet.moveCenter(r.center());
                const double dpr = p.device()->devicePixelRatioF();
                if (const QSize pixels = (sheet.size() * dpr).toSize(); page.size() != pixels) {
                    page = QPixmap(pixels);
                    page.setDevicePixelRatio(dpr);
                    page.fill(canvas ? canvas->paperColor() : QColor("#f8f4e8"));
                    QPainter paper(&page);
                    paper.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
                    if (!world.isEmpty())
                        canvas->renderWorldRegion(paper, world, QRectF(QPointF(), sheet.size()), false);
                }
                p.drawPixmap(sheet.topLeft(), page);
                drawWatermark(p, sheet, canvas && canvas->isCurrentSheetDark(), watermark());
                p.setPen(pal.sep);
                p.setBrush(Qt::NoBrush);
                p.drawRect(sheet);
            };
            rows.append(look);
        }
        note(tabletUi() ? QStringLiteral("Sale en los PDF e imágenes que exportes. En tu hoja no aparece.")
                        : QStringLiteral("La ven tus alumnos en clase y sale en los PDF e imágenes que exportes. En tu hoja no aparece."));
    } else if (m_section == QLatin1String("atajos")) {
        title(QStringLiteral("Herramientas"));
        for (int i = 0; i < shortcuts::kToolCount; ++i) {
            Row row{Row::Key, QStringLiteral("key%1").arg(i), QString::fromUtf8(shortcuts::kTools[i].name)};
            row.on = i == m_captureTool;
            row.value = row.on ? QStringLiteral("Pulsa una tecla") : shortcuts::toolKey(i);
            rows.append(row);
        }
        note(QStringLiteral("Toca una tecla para cambiarla. Si ya se usa, se intercambian."));
        if (!shortcuts::allDefault())
            rows.append({Row::Action, QStringLiteral("keysReset"), QStringLiteral("Volver a los originales")});
        title(QStringLiteral("Estos no se cambian"));
        static constexpr const char* kFixed[][2] = {
            {"Tomar un lápiz del estuche", "1 a 7"}, {"Buscar en Elementos", "Ctrl K"},
            {"Capas", "Ctrl Shift L"},
            {"Exportar", "Ctrl E"}, {"Copiar", "Ctrl C"}, {"Pegar", "Ctrl V"}, {"Agrupar", "Ctrl G"}, {"Deshacer", "Ctrl Z"}, {"Rehacer", "Ctrl Y"}};
        for (const auto& fixed : kFixed)
            rows.append({Row::Key, {}, QString::fromUtf8(fixed[0]), QString::fromLatin1(fixed[1])});
    } else if (m_section == QLatin1String("avanzado")) {
        title(QStringLiteral("Transmisión (Meet / Zoom)"));
        toggle(QStringLiteral("streamMode"), QStringLiteral("Optimizar para transmisión"),
               m_canvas && m_canvas->streamMode());
        note(QStringLiteral("Menos tirones al compartir pantalla: los GIF se detienen y el zoom va más suave."));
        title(QStringLiteral("Apuntes sobre un PDF"));
        segments(QStringLiteral("notePlacement"), QStringLiteral("Dónde van"),
                 {QStringLiteral("Automático"), QStringLiteral("Hoja nueva"), QStringLiteral("Juntos")},
                 int(CanvasWidget::notePlacement()));
        note(QStringLiteral("Al recortar un ejercicio del PDF para resolverlo aparte. Automático: lo junta con otro si queda sitio para escribir."));
        if (m_canvas) {
            title(QStringLiteral("Letra bonita"));
            toggle(QStringLiteral("hwSnap"), QStringLiteral("Alinear con los renglones"), m_canvas->handwritingConfig().snapToPaperLines);
            note(QStringLiteral("Lo demás está en la barra de abajo: mantén apretado Aa."));
        }
        if (calculatorInstalled()) {
            title(QStringLiteral("Calculadora"));
            segments(QStringLiteral("calcFormat"), QStringLiteral("Resultado"), {QStringLiteral("Fracción"), QStringLiteral("Decimal")},
                     readAppSetting(QStringLiteral("ink/smartCalcFraction"), false).toBool() ? 0 : 1);
            note(QStringLiteral("Se enciende en el menú ⋯ de arriba. Con Fracción verás 3/4 cuando el resultado sea exacto."));
        }
        rows.append(Row{Row::Gap});
        rows.append({Row::Action, QStringLiteral("welcome"), QStringLiteral("Ver bienvenida")});
#ifdef Q_OS_ANDROID
        rows.append({Row::Action, QStringLiteral("recover"), QStringLiteral("Recuperar mis cuadernos")});
        note(QStringLiteral("Si reinstalaste Finily y no los ves. Se abrirá tu carpeta: toca «Usar esta carpeta»."));
#endif
    }
    return rows;
}

void EditorSettingsModal::rebuild(bool keepScroll) {
    const HomeLook look(m_atHome);
    using Entry = SettingsNav::Entry;
    QVector<Entry> entries;
    const auto entry = [&](const char* key, const char* name, const char* icon, const char* pack = "ui") {
        entries.append({QString::fromLatin1(key), QString::fromUtf8(name), QString::fromLatin1(icon), QString::fromLatin1(pack)});
    };
    entry("apariencia", "Apariencia", "palette");
    entry("lapiz", shortcuts::kKeyboard ? "Lápiz y tableta" : "Lápiz y dedos", "pen");
    entry("guias", "Guías", "guides");
    entry("puntero", "Puntero", "sel");
    entry("rapida", "Nota rápida", "board");
    entry("marca", "Marca de agua", "sello");
    if (shortcuts::kKeyboard)
        entry("atajos", "Atajos", "bolt", "folder");
    entry("avanzado", "Avanzado", "gear");
    if (std::none_of(entries.cbegin(), entries.cend(), [this](const Entry& e) { return e.key == m_section; }))
        m_section = QStringLiteral("apariencia");
    m_nav->setEntries(entries, m_section, m_pal);
    m_backBtn->setVisible(!m_button.isEmpty());
    QString name = QStringLiteral("Ajustes");
    if (m_button == QLatin1String("quickSheets"))
        name = QStringLiteral("Tamaño");
    else if (m_button == QLatin1String("quickColors"))
        name = QStringLiteral("Color");
    else if (m_button == QLatin1String("quickTemplates"))
        name = QStringLiteral("Plantilla");
    setSheetTitle(name);
    m_form->setRows(sectionRows(), keepScroll);
}

void EditorSettingsModal::onTapped(const QString& id) {
    if (id == QLatin1String("welcome")) {
        closeSheet();
        emit welcomeRequested();
    } else if (id == QLatin1String("recover")) {
        closeSheet();
        emit recoverRequested();
    } else if (id == QLatin1String("present")) {
        closeSheet();
        emit presentRequested();
    } else if (id == QLatin1String("action")) {
        openActionMenu(false);
    } else if (id == QLatin1String("keysReset")) {
        for (int i = 0; i < shortcuts::kToolCount; ++i)
            shortcuts::setToolKey(i, QString::fromLatin1(shortcuts::kTools[i].key));
        emit toolKeysChanged();
        rebuild();
    } else if (id.startsWith(QLatin1String("key"))) {
        const int tool = id.mid(3).toInt();
        m_captureTool = m_captureTool == tool ? -1 : tool;
        setFocus();
        rebuild();
    } else {
        m_button = id;
        rebuild(false);
    }
}

void EditorSettingsModal::changeWatermark(const Watermark& mark) {
    setWatermark(mark);
    m_form->update(); // la muestra
    if (m_canvas)
        m_canvas->update(); // y con ella, la ventana de los alumnos
}

void EditorSettingsModal::onToggled(const QString& id, bool on) {
    if (id == QLatin1String("markOn")) {
        Watermark mark = watermark();
        mark.on = on;
        changeWatermark(mark);
        rebuild();
        return;
    }
    if (id == QLatin1String("quickLast")) {
        const NewDocumentSpec now = LibraryStore::quickNoteSpec();
        if (!on) // se parte de lo que ya se veía
            LibraryStore::setQuickNoteStyle(quickPaper(now), now.tpl, now.templateScale);
        LibraryStore::setQuickNoteFollowsLast(on);
        rebuild();
    } else if (id == QLatin1String("dimBars")) {
        EditorBar::setDimsWhenIdle(on);
        emit barDimmingChanged();
    } else if (id == QLatin1String("moveBars")) {
        EditorBar::setLocked(!on);
        emit barsChanged();
    } else if (id == QLatin1String("hideTop")) {
        writeAppSetting(QStringLiteral("toolbar/topHidden"), on);
        emit barsChanged();
    } else if (id == QLatin1String("androidImmersive")) {
        writeAppSetting(QStringLiteral("android/immersiveBars"), on);
#ifdef Q_OS_ANDROID
        if (const QJniObject ctx = QNativeInterface::QAndroidApplication::context(); ctx.isValid())
            ctx.callMethod<void>("setImmersiveBars", "(Z)V", jboolean(on));
#endif
    } else if (id == QLatin1String("androidPinScreen")) {
        writeAppSetting(QStringLiteral("android/lockTask"), on);
#ifdef Q_OS_ANDROID
        if (const QJniObject ctx = QNativeInterface::QAndroidApplication::context(); ctx.isValid())
            ctx.callMethod<void>("setScreenPinned", "(Z)V", jboolean(on));
#endif
    }
    if (!m_canvas)
        return;
    if (id == QLatin1String("hold")) m_canvas->setHoldToShapeEnabled(on);
    else if (id == QLatin1String("streamMode")) m_canvas->setStreamMode(on);
    else if (id == QLatin1String("tabletPointer")) m_canvas->setTabletPointerVisible(on);
    else if (id == QLatin1String("desktopPointer")) m_canvas->setDesktopPointerVisible(on);
    else if (id.startsWith(QLatin1String("guide"))) {
        SmartGuideOptions options = m_canvas->smartGuideOptions();
        if (!options.enabled) // venían todas apagadas: se enciende solo la que se toca
            options.orthoPerpGuides = options.parallelGuides = options.alignXY = options.snapKeyPoints = false;
        options.enabled = true;
        (id == QLatin1String("guideOrtho") ? options.orthoPerpGuides
         : id == QLatin1String("guideParallel") ? options.parallelGuides
         : id == QLatin1String("guideAlign") ? options.alignXY : options.snapKeyPoints) = on;
        m_canvas->setSmartGuideOptions(options);
    }
    else if (id == QLatin1String("eraserTip")) m_canvas->setStylusEraserTipEnabled(on);
    else if (id == QLatin1String("palm")) m_canvas->setPalmRejectionEnabled(on);
    else if (id == QLatin1String("hwSnap")) {
        HandwritingBeautifyConfig cfg = m_canvas->handwritingConfig();
        cfg.snapToPaperLines = on;
        m_canvas->setHandwritingConfig(cfg);
        rebuild();
    }
}

bool EditorSettingsModal::event(QEvent* event) {
    // Mientras espera una tecla, los atajos del editor no se la quedan.
    if (m_captureTool >= 0 && event->type() == QEvent::ShortcutOverride) {
        event->accept();
        return true;
    }
    return EditorSheet::event(event);
}

void EditorSettingsModal::hideEvent(QHideEvent* event) {
    qApp->removeEventFilter(this);
    m_penButtons = {};
    m_captureTool = -1;
    m_colors->hide();
    m_menu->hide();
    EditorSheet::hideEvent(event);
}

void EditorSettingsModal::keyPressEvent(QKeyEvent* event) {
    if (m_captureTool < 0) {
        if (event->key() == Qt::Key_Escape && goBack())
            return;
        EditorSheet::keyPressEvent(event);
        return;
    }
    const QString key = event->text().toUpper();
    const bool plain = !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
    if (event->key() == Qt::Key_Escape) {
        m_captureTool = -1;
        rebuild();
        return;
    }
    if (!plain || key.size() != 1 || !((key[0] >= u'A' && key[0] <= u'Z') || key[0] == u'Ñ'))
        return;
    if (key == QLatin1String("D")) {
        emit message(tr("La D ya cambia la línea a discontinua"));
        return;
    }
    const QString before = shortcuts::toolKey(m_captureTool);
    for (int i = 0; i < shortcuts::kToolCount; ++i) {
        if (i == m_captureTool || shortcuts::toolKey(i) != key)
            continue;
        shortcuts::setToolKey(i, before);
        emit message(tr("%1 ahora usa %2").arg(QString::fromUtf8(shortcuts::kTools[i].name), before));
    }
    shortcuts::setToolKey(m_captureTool, key);
    m_captureTool = -1;
    emit toolKeysChanged();
    rebuild();
}

} // namespace finily
