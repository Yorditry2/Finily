#include "ui/editor/EditorModals.h"

#include "ui/FileDialogs.h"
#include "ui/InkSmoothing.h"
#include "ui/ToolShortcuts.h"
#include "ui/home/HomePhoto.h"
#include "ui/home/HomeTheme.h"

#include "core/Utils.h"
#include "engine/LibraryStore.h"
#include "engine/MathOcrEngine.h"
#include "engine/OnnxRuntimeLoader.h"
#include "engine/PageTemplates.h"
#include "ui/CanvasWidget.h"
#include "ui/PointerLibrary.h"
#include "ui/UiIcons.h"
#include "ui/WacomPadListener.h"
#include "ui/editor/EditorBar.h"
#include "ui/editor/EditorChrome.h"
#include "ui/editor/EditorColorPopover.h"
#include "ui/home/SheetWidgets.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QUrl>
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
#include <numbers>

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

constexpr std::array<int, 3> kPointerSizes = {75, 100, 150};

// Los punteros que ofrece cada herramienta (0 escribir, 1 resaltar, 2 figuras, 3 borrar), con los propios al final.
QVector<int> pointersFor(int tool) {
    QVector<int> out;
    if (tool == 0)
        for (const PointerStyle style : kWritingPointers)
            out.append(int(style));
    else
        out.append(CanvasWidget::kOwnToolPointer[size_t(tool - 1)]);
    if (tool >= 2)
        out.append(CanvasWidget::kPointerPlain);
    if (tool == 1 || tool == 2)
        out.append(CanvasWidget::kPointerAsWriting);
    for (const OwnPointer& own : ownPointers())
        out.append(own.style);
    return out;
}

int chosenPointer(const CanvasWidget* canvas, int tool) {
    return tool == 0 ? canvas->cursorStyle() : canvas->toolPointer(CanvasWidget::PointerUse(tool - 1));
}

void choosePointer(CanvasWidget* canvas, int tool, int style) {
    if (tool == 0)
        canvas->setCursorStyle(style);
    else
        canvas->setToolPointer(CanvasWidget::PointerUse(tool - 1), style);
}

// Dónde cae el dibujo de un puntero propio en la página donde se marca su punta.
QRectF ownPointerBox(const QSizeF& area, const QSizeF& image) {
    QRectF box(QPointF(), image.scaled(160.0, 160.0, Qt::KeepAspectRatio));
    box.moveCenter(QPointF(area.width() * 0.5, area.height() * 0.5));
    return box;
}

struct QuickPaper { const char* hex; const char* name; };
constexpr std::array<QuickPaper, 5> kQuickPapers = {{
    {"#ffffff", "Blanco"}, {"#f8f4e8", "Crema"}, {"#fbcfe8", "Rosa"}, {"#16302a", "Verde pizarra"}, {"#1a1b22", "Negro"}}};
struct QuickPattern { BackgroundTemplate tpl; const char* name; };
constexpr std::array<QuickPattern, 4> kQuickPatterns = {{
    {BackgroundTemplate::Grid, "Cuadrícula"}, {BackgroundTemplate::Dots, "Puntos"},
    {BackgroundTemplate::Ruled, "Rayas"}, {BackgroundTemplate::Blank, "Lisa"}}};
constexpr std::array<double, 4> kQuickScales = {0.8, 1.0, 1.4, 2.0}; // 4, 5, 7 y 10 mm, como en «Papel»
struct QuickSheet { PageFormat up, side; const char* name; };
const QVector<QuickSheet>& quickSheets() {
    static const QVector<QuickSheet> all = [] {
        QVector<QuickSheet> sheets;
        if (tabletUi()) // la que llena la pantalla
            sheets = {{PageFormat::TabletPortrait, PageFormat::Tablet, "Tableta"}};
        return sheets + QVector<QuickSheet>{{PageFormat::A4, PageFormat::A4Landscape, "A4"},
                                            {PageFormat::Letter, PageFormat::LetterLandscape, "Carta"},
                                            {PageFormat::A5, PageFormat::A5Landscape, "A5"},
                                            {PageFormat::Slide16x9, PageFormat::Slide16x9, "16:9"}};
    }();
    return all;
}

int quickSheetIndex(PageFormat format) {
    for (int i = 0; i < int(quickSheets().size()); ++i)
        if (quickSheets().at(i).up == format || quickSheets().at(i).side == format)
            return i;
    return -1;
}

struct MarkFont { int index; const char* name; };
constexpr std::array<MarkFont, 4> kMarkFonts = {{{0, "Simple"}, {6, "Elegante"}, {4, "Cartel"}, {1, "A mano"}}};
constexpr std::array<QuickPaper, 4> kMarkColors = {{{"", "Negro"}, {"#3546d6", "Azul"}, {"#c2303a", "Rojo"}, {"#1d7a46", "Verde"}}};

// El último circulito de una fila de colores: el arcoíris abre el selector; con uno propio puesto, se ve dentro.
void paintOwnColorDot(QPainter& p, const QRectF& r, const QColor& own) {
    QConicalGradient wheel(r.center(), 90.0);
    for (int i = 0; i <= 6; ++i)
        wheel.setColorAt(i / 6.0, QColor::fromHsv((i % 6) * 60, 190, 245));
    p.setPen(Qt::NoPen);
    p.setBrush(wheel);
    p.drawEllipse(r);
    if (own.isValid()) {
        p.setBrush(own);
        p.drawEllipse(r.adjusted(5.0, 5.0, -5.0, -5.0));
    }
}

void paintColorDot(QPainter& p, const QRectF& r, const QColor& color, const EditorPalette& pal) {
    p.setPen(QPen(pal.sep, 1.0));
    p.setBrush(color);
    p.drawEllipse(r);
}

constexpr qreal kMarkRowH = 196.0; // con esto la página entra sin deslizar

// La hoja de la marca de agua dentro de su fila.
QRectF markSheet(const CanvasWidget* canvas, const QSizeF& row) {
    const QRectF world = canvas ? canvas->settledSheetWorldRect() : sheetRectForPageFormat(PageFormat::A4);
    QRectF sheet(QPointF(), (world.isEmpty() ? QSizeF(16.0, 9.0) : world.size()).scaled(row - QSizeF(28.0, 28.0), Qt::KeepAspectRatio));
    sheet.moveCenter(QPointF(row.width(), row.height()) / 2.0);
    return sheet;
}

// Lo que se agarra: la esquina que mira al centro de la hoja agranda y el punto de arriba (o abajo, si no cabe) gira.
struct MarkGrip {
    QTransform turn; // de la marca a la fila
    QSizeF half;
    QPointF corner, spin;
    double spinSide = -1.0;
};
MarkGrip markGrip(const CanvasWidget* canvas, const QSizeF& row) {
    const Watermark mark = watermark();
    const QRectF sheet = markSheet(canvas, row);
    const WatermarkSpot spot = watermarkSpot(sheet, mark);
    MarkGrip grip;
    grip.turn.translate(spot.center.x(), spot.center.y());
    grip.turn.rotate(mark.angle);
    grip.half = QSizeF(spot.box.width() / 2.0 + 5.0, spot.box.height() / 2.0 + 5.0);
    double best = -1.0;
    for (const double sx : {1.0, -1.0})
        for (const double sy : {1.0, -1.0}) {
            const QPointF at = grip.turn.map(QPointF(sx * grip.half.width(), sy * grip.half.height()));
            const double far = QLineF(at, sheet.center()).length();
            if (best < 0.0 || far < best - 0.5) {
                best = far;
                grip.corner = at;
            }
        }
    const auto spinAt = [&](double side) { return grip.turn.map(QPointF(0.0, side * (grip.half.height() + 20.0))); };
    grip.spin = spinAt(-1.0);
    if (!QRectF(QPointF(), row).adjusted(9.0, 9.0, -9.0, -9.0).contains(grip.spin)) {
        grip.spinSide = 1.0;
        grip.spin = spinAt(1.0);
    }
    return grip;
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
        leaveMark();
        m_section = key;
        m_button.clear();
        m_captureTool = -1;
        rebuild(false);
    };
    m_form = new EditorForm(m_card);
    m_backBtn = new EditorPillButton({}, false, m_card);
    m_backBtn->hide();
    connect(m_backBtn, &EditorPillButton::clicked, this, &EditorSettingsModal::goBack);
    connect(this, &EditorSheet::accepted, this, &EditorSheet::closeSheet);
    connect(m_form, &EditorForm::tapped, this, &EditorSettingsModal::onTapped);
    connect(m_form, &EditorForm::toggled, this, &EditorSettingsModal::onToggled);
    connect(m_form, &EditorForm::segmentPicked, this, &EditorSettingsModal::onPicked);
    connect(m_form, &EditorForm::slid, this, [this](const QString& id, double value) {
        if (m_canvas && id == QLatin1String("cursorSize"))
            m_canvas->setCursorSize(int(std::lround(value)));
        if (id == QLatin1String("markOpacity")) {
            Watermark mark = watermark();
            mark.opacity = int(std::lround(value));
            changeWatermark(mark);
        }
        rebuild();
    });
    connect(m_form, &EditorForm::edited, this, [this](const QString& id, const QString& text) {
        if (id == QLatin1String("pointerName")) {
            if (const OwnPointer* own = ownPointer(m_ownPointer); own && !text.trimmed().isEmpty()) {
                OwnPointer next = *own;
                next.name = text.trimmed().left(24);
                saveOwnPointer(next);
            }
            return;
        }
        if (id != QLatin1String("markText"))
            return;
        Watermark mark = watermark();
        mark.text = text.left(60);
        changeWatermark(mark);
    });
    connect(m_form, &EditorForm::pictureDragged, this, [this](const QString& id, const QPointF& at, EditorForm::DragPhase phase) {
        if (id == QLatin1String("sampleStroke")) {
            if (phase == EditorForm::DragPhase::Begin)
                m_samplePoints.clear();
            if (m_samplePoints.size() < 1600)
                m_samplePoints.append(at);
            m_form->update();
            return;
        }
        if (id == QLatin1String("markLook")) {
            dragMark(at, phase);
            return;
        }
        const OwnPointer* own = ownPointer(m_ownPointer);
        if (id != QLatin1String("pointerTip") || !own || phase != EditorForm::DragPhase::End)
            return;
        const QRectF box = ownPointerBox(m_form->rowRect(id).size(), own->image.size());
        OwnPointer next = *own;
        next.tip = {std::clamp((at.x() - box.left()) / box.width(), 0.0, 1.0), std::clamp((at.y() - box.top()) / box.height(), 0.0, 1.0)};
        saveOwnPointer(next);
        m_canvas->ownPointersChanged();
        rebuild();
    });
    m_menu = new EditorDropdownMenu(this);
    m_colors = new EditorColorPopover(m_card);
    m_colors->setDropperVisible(false); // aquí no hay hoja de donde copiar
    connect(m_colors, &EditorColorPopover::colorPicked, this, [this](const QColor& color) {
        if (m_button != QLatin1String("editar")) {
            setQuickPaper(color);
            return;
        }
        Watermark mark = watermark();
        mark.color = color;
        changeWatermark(mark);
        rebuild();
    });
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
    if (event->type() == QEvent::MouseButtonPress && m_colors->isVisible()) {
        m_colors->hide();
        event->accept();
        return true;
    }
    return EditorSheet::eventFilter(watched, event);
}

void EditorSettingsModal::onPicked(const QString& id, int index) {
    const NewDocumentSpec quick = LibraryStore::quickNoteSpec();
    if (id == QLatin1String("quickPaper")) {
        if (index == int(kQuickPapers.size())) {
            pickColor(quickPaper(quick));
            return;
        }
        setQuickPaper(QColor(QLatin1String(kQuickPapers[size_t(index)].hex)));
        return;
    } else if (id == QLatin1String("quickKind")) {
        const QuickSheet& first = quickSheets().first();
        const PageFormat fallback = tabletUi() ? first.side : first.up;
        const auto saved = pageFormatFromInt(readAppSetting(QStringLiteral("home/quickNotebookFormat"), int(fallback)).toInt());
        LibraryStore::setQuickNoteFormat(index == 0 ? PageFormat::Infinite : quickSheetIndex(saved) >= 0 ? saved : fallback);
    } else if (id == QLatin1String("quickSheet")) {
        const int now = quickSheetIndex(quick.format);
        const bool side = now >= 0 && quickSheets().at(now).up != quickSheets().at(now).side && quickSheets().at(now).side == quick.format;
        LibraryStore::setQuickNoteFormat(side ? quickSheets().at(index).side : quickSheets().at(index).up);
    } else if (id == QLatin1String("quickSide")) {
        const QuickSheet& sheet = quickSheets().at(std::max(0, quickSheetIndex(quick.format)));
        LibraryStore::setQuickNoteFormat(index == 1 ? sheet.side : sheet.up);
    } else if (id == QLatin1String("quickTpl")) {
        LibraryStore::setQuickNoteStyle(quickPaper(quick), kQuickPatterns[size_t(index)].tpl, quick.templateScale);
    } else if (id == QLatin1String("quickScale")) {
        LibraryStore::setQuickNoteStyle(quickPaper(quick), quick.tpl, kQuickScales[size_t(index)]);
    } else if (id == QLatin1String("marks")) {
        if (index < savedWatermarks().size()) {
            chooseWatermark(index);
            changeWatermark(watermark(), false);
        } else {
            openNewMark();
        }
    } else if (id == QLatin1String("markColor") && index == int(kMarkColors.size())) {
        const QColor now = watermark().color;
        pickColor(now.isValid() ? now : QColor(kMarkColors[1].hex));
        return;
    } else if (id == QLatin1String("markFont") || id == QLatin1String("markColor")) {
        Watermark mark = watermark();
        if (id == QLatin1String("markFont"))
            mark.font = kMarkFonts[size_t(index)].index;
        else
            mark.color = QColor(QLatin1String(kMarkColors[size_t(index)].hex));
        changeWatermark(mark);
    } else if (id == QLatin1String("calcFormat")) {
        writeAppSetting(QStringLiteral("ink/smartCalcFraction"), index == 1);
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
        EditorBar::setFixed(tabletUi() ? index == 0 : index == 1);
        emit barsChanged();
        emit barDimmingChanged(); // fijas no se atenúan
    } else if (id == QLatin1String("barSize")) {
        EditorBar::setSizeIndex(index);
        emit barsChanged();
    } else if (!m_canvas) {
        return;
    } else if (id == QLatin1String("rest")) {
        SmartGuideOptions options = m_canvas->smartGuideOptions();
        options.restStrength = index;
        m_canvas->setSmartGuideOptions(options);
    } else if (id == QLatin1String("pointerTool")) {
        m_pointerTool = index;
    } else if (id == QLatin1String("pointerSize")) {
        m_canvas->setCursorSize(kPointerSizes[size_t(index)]);
    } else if (id == QLatin1String("pointer")) {
        const int tool = tabletUi() ? 0 : m_pointerTool;
        const QVector<int> styles = pointersFor(tool);
        if (index >= styles.size()) {
            addPointer(tool);
            return;
        }
        choosePointer(m_canvas, tool, styles.at(index));
    } else if (id == QLatin1String("smooth")) {
        m_canvas->setStabilizer(kStabilizerPresetValues[size_t(index)]);
    }
    rebuild();
}

void EditorSettingsModal::addPointer(int tool) {
    const QString file = files::open(this, QStringLiteral("Agregar puntero"),
                                     QStandardPaths::writableLocation(QStandardPaths::PicturesLocation),
                                     QStringLiteral("Imágenes (*.png *.svg *.webp *.jpg *.jpeg *.gif *.ico *.cur)"));
    if (file.isEmpty() || !m_canvas)
        return;
    const int style = addOwnPointer(file);
    if (style < 0) {
        emit message(QStringLiteral("No se pudo abrir esa imagen"));
        return;
    }
    choosePointer(m_canvas, tool, style);
    editPointer(style);
}

void EditorSettingsModal::editPointer(int style) {
    m_ownPointer = style;
    m_button = QStringLiteral("pointer");
    rebuild(false);
}

void EditorSettingsModal::setQuickPaper(const QColor& color) {
    const NewDocumentSpec now = LibraryStore::quickNoteSpec();
    LibraryStore::setQuickNoteStyle(color, now.tpl, now.templateScale);
    rebuild();
}

void EditorSettingsModal::pickColor(const QColor& now) {
    const HomeLook look(m_atHome);
    m_colors->applyEditorTheme(m_dark);
    m_colors->setPaletteMode(false);
    m_colors->setColor(now);
    const QString id = m_button == QLatin1String("papel") ? QStringLiteral("quickPaper") : QStringLiteral("markColor");
    const QRect row = m_form->rowRect(id).translated(0, -m_form->offset()).toRect();
    const QPoint anchor = m_form->mapTo(m_card, row.topRight());
    m_colors->move(std::max(8, anchor.x() - m_colors->width() - 54),
                   std::clamp(anchor.y(), 8, std::max(8, m_card->height() - m_colors->height() - 12)));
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
    placeBack();
}

// Volver queda justo encima de lo que se está tocando y dice adónde lleva.
void EditorSettingsModal::placeBack() {
    m_backBtn->setText(m_nav->width() > 120 ? QStringLiteral("‹  %1").arg(m_sectionName) : QStringLiteral("‹  Atrás"));
    m_backBtn->move(m_form->x(), 11);
    setTitleCenter(m_button.isEmpty() || m_nav->width() <= 120 ? -1 : m_form->geometry().center().x()); // que no choque con el botón
}

void EditorSettingsModal::openSection(const QString& section) {
    m_section = section;
    m_removedMark.reset();
    m_samplePoints.clear();
    m_previousKeys.clear();
    m_captureTool = -1;
    m_button.clear();
    m_chosen.clear();
    m_pointerMore = m_canvas && std::find(kPointerSizes.begin(), kPointerSizes.end(), m_canvas->cursorSize()) == kPointerSizes.end();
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
    leaveMark();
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
    const QRect row = m_form->rowRect(shortcuts::kKeyboard ? QStringLiteral("action/") + button : QStringLiteral("action")).translated(0.0, -m_form->offset()).toRect();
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

// El menú de una fila que guarda sus opciones.
void EditorSettingsModal::openChoices(const QString& id) {
    const HomeLook look(m_atHome);
    const QVector<EditorFormRow> rows = sectionRows();
    const auto row = std::find_if(rows.cbegin(), rows.cend(), [&](const EditorFormRow& r) { return r.id == id; });
    if (row == rows.cend())
        return;
    QVector<EditorDropdownItem> items;
    for (int i = 0; i < int(row->options.size()); ++i) {
        EditorDropdownItem item;
        item.id = i;
        item.label = row->options.at(i);
        item.checked = i == row->index;
        items.append(item);
    }
    const QRect box = m_form->rowRect(id).translated(0.0, -m_form->offset()).toRect();
    m_menu->applyEditorTheme(m_dark);
    m_menu->openMenu(items, QRect(m_form->mapTo(this, QPoint(box.right() - 236, box.top())), QSize(236, box.height() - 12)), size(),
                     [this, id](int index) { onPicked(id, index); });
}

// La marca se mueve, se agranda y se gira sobre la propia muestra.
void EditorSettingsModal::dragMark(const QPointF& at, EditorForm::DragPhase phase) {
    Watermark mark = watermark();
    const QSizeF row = m_form->rowRect(QStringLiteral("markLook")).size();
    const QRectF sheet = markSheet(m_canvas, row);
    if (phase == EditorForm::DragPhase::Begin) {
        m_markDrag = {};
        if (!mark.isVisible())
            return;
        const MarkGrip grip = markGrip(m_canvas, row);
        const double toSpin = QLineF(at, grip.spin).length(), toCorner = QLineF(at, grip.corner).length();
        const QPointF local = grip.turn.inverted().map(at);
        const bool inside = std::abs(local.x()) <= grip.half.width() + 8.0 && std::abs(local.y()) <= grip.half.height() + 8.0;
        const QPointF center = grip.turn.map(QPointF());
        m_markDrag.from = at;
        m_markDrag.center = center;
        m_markDrag.size = watermarkSpot(sheet, mark).size;
        if (std::min(toSpin, toCorner) <= 16.0) {
            m_markDrag.what = toSpin < toCorner ? MarkDrag::Turn : MarkDrag::Grow;
            m_markDrag.spinSide = grip.spinSide;
            // Crece desde la esquina contraria; centrada, desde su centro.
            const bool middle = mark.repeated || mark.x == 0.5 || mark.y == 0.5;
            m_markDrag.pivot = middle ? center : 2.0 * center - grip.corner;
        } else if (inside && !mark.repeated) {
            m_markDrag.what = MarkDrag::Move;
        }
        return;
    }
    if (m_markDrag.what == MarkDrag::Nothing)
        return;
    if (phase == EditorForm::DragPhase::End) {
        m_markDrag.what = MarkDrag::Nothing;
        changeWatermark(mark);
        return;
    }
    if (m_markDrag.what == MarkDrag::Move) {
        QPointF center = m_markDrag.center + at - m_markDrag.from;
        constexpr double kSnap = 5.0;
        if (std::abs(center.x() - sheet.center().x()) < kSnap)
            center.setX(sheet.center().x());
        if (std::abs(center.y() - sheet.center().y()) < kSnap)
            center.setY(sheet.center().y());
        moveWatermark(mark, sheet, center);
    } else if (m_markDrag.what == MarkDrag::Turn) {
        const QPointF d = (at - m_markDrag.center) * -m_markDrag.spinSide;
        if (std::hypot(d.x(), d.y()) < 4.0)
            return;
        int angle = int(std::lround(std::atan2(d.x(), -d.y()) * 180.0 / std::numbers::pi));
        if (const int near = int(std::lround(angle / 45.0)) * 45; std::abs(angle - near) <= 3)
            angle = near;
        mark.angle = angle;
    } else {
        const double before = std::max(1.0, QLineF(m_markDrag.pivot, m_markDrag.from).length());
        const double grow = QLineF(m_markDrag.pivot, at).length() / before;
        mark.size = std::clamp(int(std::lround(m_markDrag.size * grow)), Watermark::kMinSize, Watermark::kMaxSize);
        mark.size = std::max(Watermark::kMinSize, watermarkSpot(sheet, mark).size);
        if (m_markDrag.pivot != m_markDrag.center)
            moveWatermark(mark, sheet, m_markDrag.pivot + (m_markDrag.center - m_markDrag.pivot) * (double(mark.size) / m_markDrag.size));
    }
    changeWatermark(mark, false);
}

void EditorSettingsModal::paintMark(QPainter& p, const QRectF& r, QPixmap& page, const EditorPalette& pal) const {
    const Watermark mark = watermark();
    const QRectF sheet = markSheet(m_canvas, r.size());
    p.translate(r.topLeft());
    const double dpr = p.device()->devicePixelRatioF();
    // Sobre su propia hoja, con lo que tenga escrito: así se ve si estorba.
    if (const QSize pixels = (sheet.size() * dpr).toSize(); page.size() != pixels) {
        page = QPixmap(pixels);
        page.setDevicePixelRatio(dpr);
        page.fill(m_canvas ? m_canvas->paperColor() : QColor("#f8f4e8"));
        const QRectF world = m_canvas ? m_canvas->settledSheetWorldRect() : QRectF();
        QPainter paper(&page);
        paper.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        if (!world.isEmpty())
            m_canvas->renderWorldRegion(paper, world, QRectF(QPointF(), sheet.size()), false);
    }
    p.drawPixmap(sheet.topLeft(), page);
    const bool dark = m_canvas && m_canvas->isCurrentSheetDark();
    drawWatermark(p, sheet, dark, mark);
    if (!mark.isVisible()) {
        p.setFont(editorFont(14, QFont::Medium));
        p.setPen(dark ? QColor("#ccccd0") : QColor("#606068"));
        p.drawText(sheet, Qt::AlignCenter, tr("Escribe tu texto"));
    }
    p.setPen(pal.sep);
    p.setBrush(Qt::NoBrush);
    p.drawRect(sheet);
    if (!mark.isVisible())
        return;
    const MarkGrip grip = markGrip(m_canvas, r.size());
    p.setPen(QPen(pal.selectionBlue, 1.0));
    if (m_markDrag.what == MarkDrag::Move) {
        if (mark.x == 0.5)
            p.drawLine(QPointF(sheet.center().x(), sheet.top()), QPointF(sheet.center().x(), sheet.bottom()));
        if (mark.y == 0.5)
            p.drawLine(QPointF(sheet.left(), sheet.center().y()), QPointF(sheet.right(), sheet.center().y()));
    }
    p.setPen(QPen(pal.selectionBlue, 1.5));
    p.drawPolygon(grip.turn.map(QPolygonF(QRectF(-grip.half.width(), -grip.half.height(), 2.0 * grip.half.width(), 2.0 * grip.half.height()))));
    p.setBrush(Qt::white);
    for (const QPointF& at : {grip.corner, grip.spin})
        p.drawEllipse(at, 6.0, 6.0);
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
    const auto segments = [&](const QString& id, const QString& text, const QStringList& options, int index) {
        Row row{Row::Segments, id, text};
        row.options = options;
        row.index = index;
        rows.append(row);
    };

    const auto link = [&](const QString& id, const QString& text, const QString& value = {}) { rows.append({Row::Link, id, text, value}); };
    const auto pick = [&](const QString& id, const QString& text, const QStringList& options, int index) {
        Row row{Row::Pick, id, text, options.value(index)};
        row.options = options;
        row.index = index;
        rows.append(row);
    };
    const auto gap = [&] { rows.append(Row{Row::Gap}); };
    const auto quickLook = [&](const NewDocumentSpec& quick) { // así nacerá
        Row look{Row::Picture};
        look.height = 200.0;
        look.tile = [quick, paper = quickPaper(quick)](QPainter& p, const QRectF& r, int, const EditorPalette& pal) {
            const bool board = quick.format == PageFormat::Infinite;
            paintQuickSheet(p, r.adjusted(20.0, 14.0, -20.0, -14.0), board ? QSizeF(16.0, 9.0) : sheetRectForPageFormat(quick.format).size(),
                            paper, quick.tpl, 12.0 * quick.templateScale, pal.sep);
        };
        rows.append(look);
        gap();
    };
    const auto markLook = [&] {
        Row look{Row::Picture, QStringLiteral("markLook")};
        look.height = kMarkRowH;
        look.on = true;
        look.tile = [this, page = QPixmap()](QPainter& p, const QRectF& r, int, const EditorPalette& pal) mutable { paintMark(p, r, page, pal); };
        rows.append(look);
        gap();
    };

    if (m_button == QLatin1String("papel")) {
        const NewDocumentSpec quick = LibraryStore::quickNoteSpec();
        const QColor paper = quickPaper(quick);
        quickLook(quick);
        Row patterns{Row::Tiles, QStringLiteral("quickTpl")};
        patterns.index = -1;
        for (int i = 0; i < int(kQuickPatterns.size()); ++i) {
            patterns.options.append(QString::fromUtf8(kQuickPatterns[size_t(i)].name));
            if (kQuickPatterns[size_t(i)].tpl == quick.tpl)
                patterns.index = i;
        }
        patterns.tile = [paper](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
            paintQuickSheet(p, r, {1.0, 1.0}, paper, kQuickPatterns[size_t(i)].tpl, 9.0, pal.sep);
        };
        rows.append(patterns);
        gap();
        Row colors{Row::Swatches, QStringLiteral("quickPaper"), QStringLiteral("Color")};
        colors.index = int(kQuickPapers.size());
        for (int i = 0; i < int(kQuickPapers.size()); ++i) {
            colors.options.append(QString::fromUtf8(kQuickPapers[size_t(i)].name));
            if (QColor(QLatin1String(kQuickPapers[size_t(i)].hex)).rgb() == paper.rgb())
                colors.index = i;
        }
        colors.options.append(QStringLiteral("Otro"));
        colors.tile = [paper, own = colors.index == int(kQuickPapers.size())](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
            if (i < int(kQuickPapers.size()))
                paintColorDot(p, r, QColor(QLatin1String(kQuickPapers[size_t(i)].hex)), pal);
            else
                paintOwnColorDot(p, r, own ? paper : QColor());
        };
        rows.append(colors);
        if (quick.format != PageFormat::Infinite && patterns.index >= 0 && quick.tpl != BackgroundTemplate::Blank) {
            const auto near = std::min_element(kQuickScales.begin(), kQuickScales.end(), [&](double a, double b) {
                return std::abs(a - quick.templateScale) < std::abs(b - quick.templateScale);
            });
            pick(QStringLiteral("quickScale"), QStringLiteral("Separación"),
                 {QStringLiteral("4 mm"), QStringLiteral("5 mm"), QStringLiteral("7 mm"), QStringLiteral("10 mm")}, int(near - kQuickScales.begin()));
        }
        return rows;
    }
    if (m_button == QLatin1String("hoja")) {
        const NewDocumentSpec quick = LibraryStore::quickNoteSpec();
        quickLook(quick);
        Row sheets{Row::Tiles, QStringLiteral("quickSheet")};
        sheets.index = quickSheetIndex(quick.format);
        sheets.columns = int(quickSheets().size());
        for (const QuickSheet& sheet : quickSheets())
            sheets.options.append(QString::fromUtf8(sheet.name));
        sheets.tile = [](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
            QRectF box(QPointF(), sheetRectForPageFormat(quickSheets().at(i).up).size().scaled(QSizeF(44.0, 44.0), Qt::KeepAspectRatio));
            box.moveCenter(r.center());
            p.setPen(Qt::NoPen);
            p.setBrush(pal.muted);
            p.drawRoundedRect(box, 4.0, 4.0);
        };
        rows.append(sheets);
        if (sheets.index >= 0 && quickSheets().at(sheets.index).up != quickSheets().at(sheets.index).side) {
            gap();
            segments(QStringLiteral("quickSide"), {}, {QStringLiteral("Vertical"), QStringLiteral("Horizontal")},
                     quickSheets().at(sheets.index).side == quick.format);
        }
        return rows;
    }
    if (m_button == QLatin1String("donde")) {
        toggle(QStringLiteral("markSheet"), QStringLiteral("En mi hoja"), watermarkShown(WatermarkPlace::Sheet));
        toggle(QStringLiteral("markAudience"), QStringLiteral("En la ventana de alumnos"), watermarkShown(WatermarkPlace::Audience));
        toggle(QStringLiteral("markExport"), QStringLiteral("Al exportar"), watermarkShown(WatermarkPlace::Export));
        return rows;
    }
    if (m_button == QLatin1String("editar")) {
        const Watermark mark = watermark();
        markLook();
        if (!mark.useImage) {
            Row text{Row::Field, QStringLiteral("markText"), QStringLiteral("Texto")};
            text.value = mark.text;
            text.hint = QStringLiteral("Tu nombre o el de tu academia");
            rows.append(text);
            Row letters{Row::Swatches, QStringLiteral("markFont"), QStringLiteral("Letra")};
            letters.index = -1;
            for (int i = 0; i < int(kMarkFonts.size()); ++i) {
                letters.options.append(QString::fromUtf8(kMarkFonts[size_t(i)].name));
                if (kMarkFonts[size_t(i)].index == mark.font)
                    letters.index = i;
            }
            letters.tile = [](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
                p.setPen(Qt::NoPen);
                p.setBrush(pal.fill1);
                p.drawEllipse(r);
                p.setPen(pal.text);
                p.setFont(textFont(14.0, kMarkFonts[size_t(i)].index));
                p.drawText(r, Qt::AlignCenter, QStringLiteral("Aa"));
            };
            rows.append(letters);
            Row colors{Row::Swatches, QStringLiteral("markColor"), QStringLiteral("Color")};
            colors.index = int(kMarkColors.size());
            for (int i = 0; i < int(kMarkColors.size()); ++i) {
                colors.options.append(QString::fromUtf8(kMarkColors[size_t(i)].name));
                if (QColor(QLatin1String(kMarkColors[size_t(i)].hex)) == mark.color)
                    colors.index = i;
            }
            colors.options.append(QStringLiteral("Otro"));
            colors.tile = [color = mark.color, own = colors.index == int(kMarkColors.size())](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
                if (i < int(kMarkColors.size()))
                    paintColorDot(p, r, i == 0 ? pal.text : QColor(QLatin1String(kMarkColors[size_t(i)].hex)), pal);
                else
                    paintOwnColorDot(p, r, own ? color : QColor());
            };
            rows.append(colors);
        } else {
            link(QStringLiteral("markImage"), QStringLiteral("Imagen"), QStringLiteral("Cambiar"));
            if (watermarkImageHasWhite(mark))
                toggle(QStringLiteral("markWhite"), QStringLiteral("Quitar el fondo blanco"), mark.dropWhite);
        }
        Row opacity{Row::Slider, QStringLiteral("markOpacity"), QStringLiteral("Opacidad")};
        opacity.min = Watermark::kMinOpacity;
        opacity.index = mark.opacity;
        opacity.value = QStringLiteral("%1 %").arg(mark.opacity);
        rows.append(opacity);
        toggle(QStringLiteral("markRepeat"), QStringLiteral("Repetir en toda la hoja"), mark.repeated);
        gap();
        rows.append({Row::Action, QStringLiteral("markRemove"), QStringLiteral("Eliminar")});
        rows.last().on = true;
        return rows;
    }
    if (m_button == QLatin1String("acerca")) {
        rows.append({Row::Info, {}, tr("Versión"), QCoreApplication::applicationVersion()});
        rows.append(Row{Row::Gap});
        rows.append({Row::Action, QStringLiteral("webIssues"), tr("Reportar un problema")});
        rows.append({Row::Action, QStringLiteral("webPrivacy"), tr("Privacidad")});
        rows.append({Row::Action, QStringLiteral("webCode"), tr("Código y licencias")});
        return rows;
    }
    if (m_button == QLatin1String("otros")) {
        static constexpr const char* kFixed[][2] = {
            {"Lápices de la barra", "1 · 2 · 3"}, {"Deshacer y rehacer", "Ctrl+Z · Ctrl+Y"}, {"Copiar y pegar", "Ctrl+C · Ctrl+V"}, {"Agrupar", "Ctrl G"},
            {"Buscar en Elementos", "Ctrl K"}, {"Capas", "Ctrl Shift L"}, {"Exportar", "Ctrl E"}};
        for (const auto& fixed : kFixed)
            rows.append({Row::Info, {}, QString::fromUtf8(fixed[0]), QString::fromUtf8(fixed[1])});
        return rows;
    }
    if (m_button == QLatin1String("pointer")) {
        const OwnPointer* own = ownPointer(m_ownPointer);
        if (!own)
            return rows;
        title(QStringLiteral("Toca la punta que escribe"));
        Row look{Row::Picture, QStringLiteral("pointerTip")};
        look.on = true;
        look.tile = [own = *own](QPainter& p, const QRectF& r, int, const EditorPalette& pal) {
            p.setPen(Qt::NoPen);
            p.setBrush(pal.subtle);
            p.drawRoundedRect(r, 18.0, 18.0);
            const QRectF box = ownPointerBox(r.size(), own.image.size()).translated(r.topLeft());
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            p.drawPixmap(box, own.image, QRectF(own.image.rect()));
            const QPointF tip = box.topLeft() + QPointF(own.tip.x() * box.width(), own.tip.y() * box.height());
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(Qt::white, 5.0));
            p.drawEllipse(tip, 8.0, 8.0);
            p.setPen(QPen(pal.selectionBlue, 2.5));
            p.drawEllipse(tip, 8.0, 8.0);
        };
        rows.append(look);
        rows.append(Row{Row::Gap});
        Row name{Row::Field, QStringLiteral("pointerName"), QStringLiteral("Nombre")};
        name.value = own->name;
        rows.append(name);
        rows.append({Row::Action, QStringLiteral("pointerRemove"), QStringLiteral("Quitar puntero")});
        return rows;
    }
    if (m_section == QLatin1String("lapiz")) {
        const auto smooth = [&] {
            segments(QStringLiteral("smooth"), QStringLiteral("Suavizar el trazo"), {QStringLiteral("Poco"), QStringLiteral("Normal"), QStringLiteral("Mucho")},
                     m_canvas ? stabilizerPresetIndex(m_canvas->stabilizer()) : 1);
        };
#ifdef Q_OS_ANDROID
        smooth();
        rows.append(Row{Row::Gap});
        rows.append({Row::Pick, QStringLiteral("action"), tr("Botón del lápiz"), tabletActionName(buttonAction(chosenButton()))});
        toggle(QStringLiteral("palm"), QStringLiteral("Solo escribe el lápiz"), m_canvas && m_canvas->palmRejectionEnabled());
        note(QStringLiteral("Con esto apagado también puedes dibujar con el dedo."));
        title(QStringLiteral("Con los dedos"));
        static constexpr const char* kGestures[][2] = {
            {"Mover la hoja", "Un dedo"}, {"Acercar o alejar", "Pellizco"},
            {"Deshacer", "Toque con dos dedos"}, {"Rehacer", "Toque con tres dedos"}, {"Abrir el menú", "Un dedo quieto"}};
        for (const auto& gesture : kGestures)
            rows.append({Row::Info, {}, QString::fromUtf8(gesture[0]), QString::fromUtf8(gesture[1])});
#else
        const auto assignment = [&](const QString& button, const QString& label) {
            Row row{Row::Pick, QStringLiteral("action/") + button, label, tabletActionName(buttonAction(button))};
            row.on = m_chosen == button;
            rows.append(row);
        };
        const int penButtons = penButtonSeen(QStringLiteral("upper")) ? 2 : int(penButtonSeen(QStringLiteral("lower")));
        if (penButtons > 0)
            assignment(QStringLiteral("lower"), tr("Lápiz · botón 1"));
        if (penButtons > 1)
            assignment(QStringLiteral("upper"), tr("Lápiz · botón 2"));
        if (penButtons && m_padButtons)
            gap();
        for (int i = 0; i < m_padButtons; ++i)
            assignment(QStringLiteral("pad%1").arg(i), tr("Tableta · botón %1").arg(i + 1));
        if (penButtonSeen(QStringLiteral("eraserTip")))
            toggle(QStringLiteral("eraserTip"), QStringLiteral("Borrar con la goma del lápiz"), m_canvas && m_canvas->stylusEraserTipEnabled());
        if (penButtons == 0)
            note(QStringLiteral("Acerca el lápiz y aprieta su botón para que salga aquí."));
        rows.append(Row{Row::Gap});
        smooth();
        Row sample{Row::Picture, QStringLiteral("sampleStroke")};
        sample.height = 100;
        sample.on = true;
        sample.tile = [this](QPainter& p, const QRectF& r, int, const EditorPalette& pal) {
            const QRectF paper = r.adjusted(8, 0, -8, -8);
            p.setBrush(pal.card);
            p.setPen(Qt::NoPen);
            p.drawRoundedRect(paper, 12, 12);
            if (m_samplePoints.isEmpty()) {
                p.setPen(pal.text2);
                p.setFont(editorFont(14, QFont::Medium));
                p.drawText(paper, Qt::AlignCenter, tr("Prueba un trazo aquí"));
                return;
            }
            p.setClipRect(paper, Qt::IntersectClip);
            p.translate(r.topLeft());
            InkSmoother smoother;
            configureInkSmoothing(smoother, m_canvas ? m_canvas->stabilizer() : 0.5, false, 1.0);
            Stroke stroke;
            for (const auto& point : m_samplePoints)
                smoother.add(stroke, {point.x(), point.y()});
            QPolygonF line;
            for (const auto& point : std::as_const(stroke.points))
                line.append(QPointF(point.x, point.y));
            p.setPen(QPen(pal.text, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            if (line.size() == 1)
                p.drawPoint(line.first());
            else
                p.drawPolyline(line);
        };
        rows.append(sample);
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
        toggle(QStringLiteral("guideOrtho"), QStringLiteral("Enderezar horizontal y vertical"), guides.enabled && guides.orthoPerpGuides);
        toggle(QStringLiteral("guideParallel"), QStringLiteral("Paralelas y perpendiculares"), guides.enabled && guides.parallelGuides);
        title(QStringLiteral("Al mover"));
        toggle(QStringLiteral("guideAlign"), QStringLiteral("Alinear con lo demás"), guides.enabled && guides.alignXY);
        toggle(QStringLiteral("guidePoints"), QStringLiteral("Unir puntas y centros"), guides.enabled && guides.snapKeyPoints);
        toggle(QStringLiteral("restOn"), tr("Ajustar al borde de otra figura"), guides.restOnShapes);
        if (guides.restOnShapes)
            segments(QStringLiteral("rest"), tr("Intensidad del ajuste"),
                     {QStringLiteral("Suave"), QStringLiteral("Normal"), QStringLiteral("Fuerte")}, guides.restStrength);
    } else if (m_section == QLatin1String("puntero") && m_canvas) {
        const int tool = tabletUi() ? 0 : m_pointerTool;
        if (!tabletUi()) {
            segments(QStringLiteral("pointerTool"), {}, {QStringLiteral("Escribir"), QStringLiteral("Resaltar"), QStringLiteral("Figuras"), QStringLiteral("Borrar")}, tool);
            rows.append(Row{Row::Gap});
        }
        const QVector<int> styles = pointersFor(tool);
        const int chosen = chosenPointer(m_canvas, tool);
        Row tiles{Row::Tiles, QStringLiteral("pointer")};
        for (const int style : styles)
            tiles.options.append(style >= 0 ? pointerName(PointerStyle(style))
                                 : style == CanvasWidget::kPointerAsWriting ? QStringLiteral("Como al escribir")
                                 : tool == 3 ? QStringLiteral("Solo círculo") : QStringLiteral("Cruz fina"));
        tiles.options.append(QStringLiteral("Agregar"));
        tiles.index = int(styles.indexOf(chosen));
        tiles.columns = std::clamp(int(tiles.options.size()), 4, 5);
        tiles.tile = [styles, tool, ink = inkOnPanel(m_canvas->inkColor(), m_pal), dark = m_dark,
                      writing = m_canvas->cursorStyle()](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
            if (i >= styles.size()) {
                paintUiIcon(&p, QRectF(r.center() - QPointF(12.0, 12.0), QSizeF(24.0, 24.0)), QStringLiteral("plus"), pal.text2);
                return;
            }
            const int style = styles[i] == CanvasWidget::kPointerAsWriting ? writing : styles[i];
            p.translate(r.center());
            const OwnPointer* own = ownPointer(style);
            if (tool == 3 && !own) {
                p.setPen(QPen(pal.accent, 1.3));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(QPointF(), 11.0, 11.0);
            } else if (style == CanvasWidget::kPointerPlain) {
                p.setPen(QPen(pal.text, 1.3));
                p.drawLine(QPointF(-9, 0), QPointF(9, 0));
                p.drawLine(QPointF(0, -9), QPointF(0, 9));
            }
            if (style == CanvasWidget::kPointerPlain)
                return;
            const PointerStyle shown = PointerStyle(style);
            if (own) {
                const QSizeF box = QSizeF(own->image.size()).scaled(34.0, 34.0, Qt::KeepAspectRatio);
                p.translate((own->tip.x() - 0.5) * box.width(), (own->tip.y() - 0.5) * box.height());
            } else {
                p.translate(shown == PointerStyle::Marker ? QPointF(-9, 9)
                            : shown == PointerStyle::Drafting ? QPointF(-20, -19)
                            : shown == PointerStyle::Arrow ? QPointF(-8, -11)
                            : shown == PointerStyle::Pencil || shown == PointerStyle::Nib ? QPointF(-11, -11) : QPointF());
            }
            paintPointer(p, shown, ink, dark);
        };
        rows.append(tiles);
        rows.append(Row{Row::Gap});
        if (const OwnPointer* own = ownPointer(chosen))
            rows.append({Row::Link, QStringLiteral("pointerEdit"), QStringLiteral("Editar «%1»").arg(own->name)});
        const auto preset = std::find(kPointerSizes.begin(), kPointerSizes.end(), m_canvas->cursorSize());
        segments(QStringLiteral("pointerSize"), QStringLiteral("Tamaño"), {QStringLiteral("Pequeño"), QStringLiteral("Normal"), QStringLiteral("Grande")},
                 preset == kPointerSizes.end() ? -1 : int(preset - kPointerSizes.begin()));
        Row more{Row::Link, QStringLiteral("pointerMore"), QStringLiteral("Avanzado")};
        more.on = m_pointerMore;
        rows.append(more);
        if (m_pointerMore) {
            Row size{Row::Slider, QStringLiteral("cursorSize"), QStringLiteral("Tamaño exacto")};
            size.min = CanvasWidget::kCursorMinPercent;
            size.max = CanvasWidget::kCursorMaxPercent;
            size.step = 5.0;
            size.index = m_canvas->cursorSize();
            size.value = QStringLiteral("%1 %").arg(size.index);
            rows.append(size);
        }
        if (tabletUi()) {
            rows.append(Row{Row::Gap});
            toggle(QStringLiteral("tabletPointer"), QStringLiteral("Mostrar puntero al escribir"),
                   m_canvas->tabletPointerVisible());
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
        const bool notebook = quick.format != PageFormat::Infinite;
        quickLook(quick);
        segments(QStringLiteral("quickKind"), {}, {QStringLiteral("Pizarra"), QStringLiteral("Cuaderno")}, notebook);
        gap();
        const auto pattern = std::find_if(kQuickPatterns.begin(), kQuickPatterns.end(), [&](const QuickPattern& p) { return p.tpl == quick.tpl; });
        link(QStringLiteral("papel"), tr("Fondo y pauta"),
             pattern == kQuickPatterns.end() ? QStringLiteral("Plantilla") : QString::fromUtf8(pattern->name));
        rows.last().tile = [paper = quickPaper(quick)](QPainter& p, const QRectF& r, int, const EditorPalette& pal) { paintColorDot(p, r, paper, pal); };
        if (notebook) {
            const int at = quickSheetIndex(quick.format);
            const bool side = at >= 0 && quickSheets().at(at).up != quickSheets().at(at).side && quickSheets().at(at).side == quick.format;
            link(QStringLiteral("hoja"), tr("Formato y orientación"),
                 at < 0 ? QString() : QString::fromUtf8(quickSheets().at(at).name) + (side ? QStringLiteral(" horizontal") : QString()));
        }
    } else if (m_section == QLatin1String("apariencia")) {
        const bool pc = !tabletUi();
        if (!pc)
            title(QStringLiteral("Tema"));
        segments(QStringLiteral("theme"), QStringLiteral("Modo"), {QStringLiteral("Claro"), QStringLiteral("Oscuro")}, savedThemeMode());
        if (pc) {
            Row photo{Row::Photo, QStringLiteral("photo"), QStringLiteral("Imagen de fondo en Inicio")};
            photo.on = homephoto::exists();
            photo.picture = homephoto::thumbnail();
            rows.append(photo);
            gap();
            Row preview{Row::Picture};
            preview.height = 136;
            const int tools = readAppSetting(QStringLiteral("toolbar/dockMode"), 1).toInt();
            const int options = readAppSetting(QStringLiteral("toolbar/optionsMode"), 2).toInt();
            preview.tile = [tools, options](QPainter& p, const QRectF& r, int, const EditorPalette& pal) {
                const bool fixed = EditorBar::isFixed();
                const qreal t = 12 * EditorBar::scale();
                QRectF box(0, 0, std::min(270.0, r.width() - 16), r.height() - 8);
                box.moveCenter(r.center());
                p.save();
                QPainterPath clip;
                clip.addRoundedRect(box, 10, 10);
                p.setClipPath(clip);
                p.fillRect(box, pal.fill2);
                const auto bar = [&](QRectF area, bool vertical, int count) {
                    p.setPen(Qt::NoPen);
                    p.setBrush(pal.fixedBarSurface());
                    p.drawRoundedRect(area, fixed ? 0 : t/2, fixed ? 0 : t/2);
                    for (int i = 0; i < count; ++i) {
                        const qreal delta = (i - (count - 1) * .5) * t * .72;
                        p.setBrush(i == 1 ? pal.selectionBlue : pal.text2);
                        p.drawEllipse(area.center() + (vertical ? QPointF(0, delta) : QPointF(delta, 0)), t*.15, t*.15);
                    }
                };
                const qreal gap = fixed ? 0 : 4;
                bar(QRectF(box.left()+gap, box.top()+gap, fixed ? box.width() : 5*t, t), false, 3);
                for (int i = 0; i < 2; ++i) {
                    const int side = i ? options : tools;
                    const bool vertical = side == 1 || side == 3;
                    const qreal offset = gap + (i && tools == options ? t+gap : 0);
                    const qreal length = fixed ? (vertical ? box.height()-t : box.width()) : (vertical ? 4.3 : 7)*t;
                    const qreal x = side == 1 ? box.left()+offset : box.right()-offset-t;
                    const qreal y = side == 0 ? box.top()+gap+t+offset : box.bottom()-offset-t;
                    bar(vertical ? QRectF(x, box.center().y()+(t-length)/2, t, length)
                                 : QRectF(box.center().x()-length/2, y, length, t), vertical, vertical ? 5 : 8);
                }
                p.restore();
            };
            rows.append(preview);
            gap();
            segments(QStringLiteral("barSeat"), QStringLiteral("Barras"), {QStringLiteral("Flotantes"), QStringLiteral("Fijas")}, EditorBar::isFixed());
            segments(QStringLiteral("barSize"), tr("Tamaño"), {tr("Pequeñas"), tr("Normales"), tr("Grandes")}, EditorBar::sizeIndex());
            if (!EditorBar::isFixed())
                toggle(QStringLiteral("dimBars"), tr("Atenuar la barra inferior en reposo"), EditorBar::dimsWhenIdle());
            segments(QStringLiteral("openDocs"), tr("Pestañas"), {tr("Solo la actual"), tr("Todas")},
                     std::clamp(readAppSetting(QStringLiteral("toolbar/openDocsMode"), 0).toInt(), 0, 1));
        } else {
            title(QStringLiteral("Barra de abajo"));
            toggle(QStringLiteral("dimBars"), QStringLiteral("Atenuar cuando no la uses"), EditorBar::dimsWhenIdle());
        }
        if (tabletUi()) {
            title(QStringLiteral("Barras"));
            segments(QStringLiteral("barSize"), QStringLiteral("Tamaño"), {QStringLiteral("Pequeña"), QStringLiteral("Normal"), QStringLiteral("Grande")},
                     EditorBar::sizeIndex());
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
        if (!pc) {
            rows.append(Row{Row::Gap});
            segments(QStringLiteral("openDocs"), QStringLiteral("Documentos abiertos"),
                     {QStringLiteral("Solo el actual"), QStringLiteral("Todos")},
                     std::clamp(readAppSetting(QStringLiteral("toolbar/openDocsMode"), 0).toInt(), 0, 1));
        }
    } else if (m_section == QLatin1String("marca")) {
        const bool on = watermark().on;
        toggle(QStringLiteral("markOn"), QStringLiteral("Marca de agua"), on);
        if (on) {
            gap();
            const QVector<Watermark> marks = savedWatermarks();
            Row tiles{Row::Tiles, QStringLiteral("marks")};
            tiles.options = QStringList(marks.size(), QString()) + QStringList(QStringLiteral("Nueva")); // cada una se reconoce sola
            tiles.index = currentWatermark();
            tiles.columns = 3;
            tiles.height = 112.0;
            const QColor paper = m_canvas ? m_canvas->paperColor() : QColor(Qt::white);
            tiles.tile = [marks, paper, pictures = QVector<QPixmap>(marks.size())](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) mutable {
                if (i >= marks.size()) {
                    paintUiIcon(&p, QRectF(r.center() - QPointF(12.0, 12.0), QSizeF(24.0, 24.0)), QStringLiteral("plus"), pal.text2);
                    return;
                }
                QPixmap& picture = pictures[i];
                const double dpr = p.device()->devicePixelRatioF();
                if (const QSize pixels = (r.size() * dpr).toSize(); picture.size() != pixels) { // grande, derecha y sin transparencia
                    picture = QPixmap(pixels);
                    picture.setDevicePixelRatio(dpr);
                    picture.fill(Qt::transparent);
                    Watermark mark = marks.at(i);
                    mark.on = true;
                    mark.repeated = false;
                    mark.x = mark.y = 0.5;
                    mark.angle = 0;
                    mark.opacity = 100;
                    mark.size = mark.useImage ? Watermark::kMaxSize : 500;
                    QPainter tile(&picture);
                    tile.setRenderHint(QPainter::Antialiasing);
                    tile.setPen(Qt::NoPen);
                    tile.setBrush(paper);
                    tile.drawRoundedRect(QRectF(QPointF(), r.size()), 10.0, 10.0);
                    drawWatermark(tile, QRectF(QPointF(), r.size()).adjusted(8.0, 8.0, -8.0, -8.0), isDarkPaper(paper), mark);
                }
                p.drawPixmap(r.topLeft(), picture);
            };
            rows.append(tiles);
            gap();
            if (!marks.isEmpty())
                link(QStringLiteral("editar"), QStringLiteral("Editar"));
            QStringList places;
            if (watermarkShown(WatermarkPlace::Sheet))
                places.append(QStringLiteral("Mi hoja"));
            if (watermarkShown(WatermarkPlace::Audience))
                places.append(QStringLiteral("Alumnos"));
            if (watermarkShown(WatermarkPlace::Export))
                places.append(QStringLiteral("Exportar"));
            link(QStringLiteral("donde"), QStringLiteral("Dónde se ve"),
                 places.size() == 3 ? QStringLiteral("En todo") : places.isEmpty() ? QStringLiteral("En ninguno") : places.join(QStringLiteral(" y ")));
            if (m_removedMark) {
                gap();
                rows.append({Row::Action, QStringLiteral("markUndo"), QStringLiteral("Deshacer eliminar")});
            }
        }
    } else if (m_section == QLatin1String("atajos")) {
        for (int n = 0; n < shortcuts::kToolCount; ++n) { // en dos columnas: la primera mitad a la izquierda
            const int i = n / 2 + (n % 2 ? (shortcuts::kToolCount + 1) / 2 : 0);
            Row row{Row::Key, QStringLiteral("key%1").arg(i), QString::fromUtf8(shortcuts::kTools[i].name)};
            row.half = true;
            row.on = i == m_captureTool;
            row.value = row.on ? QStringLiteral("Pulsa una tecla") : shortcuts::toolKey(i);
            rows.append(row);
        }
        gap();
        link(QStringLiteral("otros"), QStringLiteral("Otros atajos"));
        if (!m_previousKeys.isEmpty())
            rows.append({Row::Action, QStringLiteral("keysUndo"), tr("Deshacer cambio de atajos")});
        if (!shortcuts::allDefault())
            rows.append({Row::Action, QStringLiteral("keysReset"), QStringLiteral("Volver a los originales")});
    } else if (m_section == QLatin1String("avanzado")) {
        toggle(QStringLiteral("streamMode"), QStringLiteral("Compartir pantalla sin tirones"), m_canvas && m_canvas->streamMode());
        pick(QStringLiteral("notePlacement"), tr("Recortes de PDF"),
             {tr("Automático"), tr("Una hoja por recorte"), tr("Agrupar en una hoja")}, int(CanvasWidget::notePlacement()));
        if (calculatorInstalled())
            pick(QStringLiteral("calcFormat"), QStringLiteral("Resultados de la calculadora"), {QStringLiteral("0.75"), QStringLiteral("3/4")},
                 readAppSetting(QStringLiteral("ink/smartCalcFraction"), false).toBool());
        gap();
        link(QStringLiteral("acerca"), tr("Acerca de Finily"));
#ifdef Q_OS_ANDROID
        rows.append(Row{Row::Gap});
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
    for (const Entry& e : std::as_const(entries))
        if (e.key == m_section)
            m_sectionName = e.name;
    placeBack();
    m_backBtn->setVisible(!m_button.isEmpty());
    QString name = QStringLiteral("Ajustes");
    if (m_button == QLatin1String("pointer"))
        name = QStringLiteral("Mi puntero");
    else if (m_button == QLatin1String("papel"))
        name = tr("Fondo y pauta");
    else if (m_button == QLatin1String("hoja"))
        name = tr("Formato y orientación");
    else if (m_button == QLatin1String("editar"))
        name = QStringLiteral("Editar");
    else if (m_button == QLatin1String("donde"))
        name = QStringLiteral("Dónde se ve");
    else if (m_button == QLatin1String("otros"))
        name = QStringLiteral("Otros atajos");
    else if (m_button == QLatin1String("acerca"))
        name = tr("Acerca de Finily");
    setSheetTitle(name);
    m_form->setRows(sectionRows(), keepScroll);
}

void EditorSettingsModal::onTapped(const QString& id) {
    if (id.startsWith(QLatin1String("web"))) {
        const QString site = QStringLiteral("https://github.com/Yorditry2/Finily");
        QDesktopServices::openUrl(QUrl(id == QLatin1String("webIssues")    ? site + QStringLiteral("/issues")
                                       : id == QLatin1String("webPrivacy") ? site + QStringLiteral("/blob/main/PRIVACY.md")
                                                                           : site));
    } else if (id == QLatin1String("recover")) {
        closeSheet();
        emit recoverRequested();
    } else if (id == QLatin1String("present")) {
        closeSheet();
        emit presentRequested();
    } else if (id.startsWith(QLatin1String("action/"))) {
        m_chosen = id.mid(7);
        rebuild();
        openActionMenu(false);
    } else if (id == QLatin1String("action")) {
        openActionMenu(false);
    } else if (id == QLatin1String("pointerMore")) {
        m_pointerMore = !m_pointerMore;
        rebuild();
    } else if (id == QLatin1String("pointerEdit")) {
        editPointer(chosenPointer(m_canvas, tabletUi() ? 0 : m_pointerTool));
    } else if (id == QLatin1String("pointerRemove")) {
        removeOwnPointer(m_ownPointer);
        m_canvas->ownPointersChanged();
        goBack();
    } else if (id == QLatin1String("markImage")) {
        if (const qint64 image = pickMarkImage()) {
            Watermark mark = watermark();
            mark.image = image;
            changeWatermark(mark);
            rebuild();
        }
    } else if (id == QLatin1String("markRemove")) {
        const Watermark mark = watermark();
        if (!mark.isEmpty())
            m_removedMark = {currentWatermark(), mark};
        removeWatermark(currentWatermark());
        changeWatermark(watermark(), false);
        goBack();
    } else if (id == QLatin1String("markUndo") && m_removedMark) {
        const auto [index, mark] = *std::exchange(m_removedMark, std::nullopt);
        insertWatermark(index, mark);
        changeWatermark(watermark(), false);
        rebuild();
    } else if (id == QLatin1String("keysUndo") && m_previousKeys.size() == shortcuts::kToolCount) {
        for (int i = 0; i < shortcuts::kToolCount; ++i)
            shortcuts::setToolKey(i, m_previousKeys.at(i));
        m_previousKeys.clear();
        m_captureTool = -1;
        emit toolKeysChanged();
        rebuild();
    } else if (id == QLatin1String("keysReset")) {
        m_captureTool = -1;
        m_previousKeys.clear();
        for (int i = 0; i < shortcuts::kToolCount; ++i)
            m_previousKeys.append(shortcuts::toolKey(i));
        for (int i = 0; i < shortcuts::kToolCount; ++i)
            shortcuts::setToolKey(i, QString::fromLatin1(shortcuts::kTools[i].key));
        emit toolKeysChanged();
        rebuild();
    } else if (id.startsWith(QLatin1String("key"))) {
        const int tool = id.mid(3).toInt();
        m_captureTool = m_captureTool == tool ? -1 : tool;
        setFocus();
        rebuild();
    } else if (static constexpr const char* kPages[] = {"papel", "hoja", "editar", "donde", "otros", "acerca"};
               std::find(std::begin(kPages), std::end(kPages), id) != std::end(kPages)) {
        m_captureTool = -1;
        m_button = id;
        rebuild(false);
    } else {
        openChoices(id);
    }
}

void EditorSettingsModal::changeWatermark(const Watermark& mark, bool store) {
    setWatermark(mark, store);
    m_form->update(); // la muestra
    if (m_canvas)
        m_canvas->update(); // y con ella, la ventana de los alumnos
}

qint64 EditorSettingsModal::pickMarkImage() {
    const QString file = files::open(this, QStringLiteral("Imagen de la marca"),
                                     QStandardPaths::writableLocation(QStandardPaths::PicturesLocation),
                                     QStringLiteral("Imágenes (*.png *.svg *.webp *.jpg *.jpeg *.bmp)"));
    const qint64 image = file.isEmpty() ? 0 : storeWatermarkImage(file);
    if (!file.isEmpty() && !image)
        emit message(QStringLiteral("No se pudo abrir esa imagen"));
    return image;
}

void EditorSettingsModal::openNewMark() {
    const HomeLook look(m_atHome);
    QVector<EditorDropdownItem> items(2);
    items[0].id = 0;
    items[0].label = QStringLiteral("Texto");
    items[0].iconName = QStringLiteral("text");
    items[1].id = 1;
    items[1].label = QStringLiteral("Imagen");
    items[1].iconName = QStringLiteral("img");
    const QRect tile = m_form->tileRect(QStringLiteral("marks"), int(savedWatermarks().size())).translated(0.0, -m_form->offset()).toRect();
    m_menu->applyEditorTheme(m_dark);
    m_menu->openMenu(items, QRect(m_form->mapTo(this, tile.topLeft()), tile.size()), size(), [this](int kind) {
        Watermark mark;
        mark.on = true;
        mark.useImage = kind == 1;
        if (mark.useImage && !(mark.image = pickMarkImage()))
            return;
        insertWatermark(int(savedWatermarks().size()), mark);
        m_removedMark.reset();
        changeWatermark(watermark(), false);
        m_button = QStringLiteral("editar");
        rebuild(false);
    });
}

void EditorSettingsModal::leaveMark() {
    if (m_button != QLatin1String("editar") || currentWatermark() < 0 || !watermark().isEmpty())
        return;
    removeWatermark(currentWatermark());
    changeWatermark(watermark(), false);
}

void EditorSettingsModal::onToggled(const QString& id, bool on) {
    for (const auto& [name, place] : {std::pair{"markSheet", WatermarkPlace::Sheet}, {"markAudience", WatermarkPlace::Audience},
                                      {"markExport", WatermarkPlace::Export}}) {
        if (id != QLatin1String(name))
            continue;
        setWatermarkShown(place, on);
        changeWatermark(watermark(), false);
        rebuild();
        return;
    }
    if (id.startsWith(QLatin1String("mark"))) {
        Watermark mark = watermark();
        if (id == QLatin1String("markOn")) {
            mark.on = on;
        } else if (id == QLatin1String("markWhite")) {
            mark.dropWhite = on;
        } else { // repetida va inclinada y tenue, salvo que ya se haya tocado
            mark.repeated = on;
            if (mark.angle == (on ? 0 : Watermark::kRepeatedAngle))
                mark.angle = on ? Watermark::kRepeatedAngle : 0;
            if (mark.opacity == (on ? Watermark::kOpacity : Watermark::kRepeatedOpacity))
                mark.opacity = on ? Watermark::kRepeatedOpacity : Watermark::kOpacity;
        }
        changeWatermark(mark);
        rebuild();
        return;
    }
    if (id == QLatin1String("dimBars")) {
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
    else if (id == QLatin1String("restOn")) {
        SmartGuideOptions options = m_canvas->smartGuideOptions();
        options.restOnShapes = on;
        m_canvas->setSmartGuideOptions(options);
        rebuild();
    }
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
    leaveMark();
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
    if (key == before) {
        m_captureTool = -1;
        rebuild();
        return;
    }
    m_previousKeys.clear();
    for (int i = 0; i < shortcuts::kToolCount; ++i)
        m_previousKeys.append(shortcuts::toolKey(i));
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
