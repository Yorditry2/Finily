#include "ui/editor/EditorModals.h"

#include "ui/ToolShortcuts.h"
#include "ui/home/HomeTheme.h"

#include "core/Utils.h"
#include "engine/LibraryStore.h"
#include "engine/OnnxRuntimeLoader.h"
#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"

#include <QFileInfo>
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
#include <QTabletEvent>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {

QString tabletActionName(TabletAction act) {
    switch (act) {
    case TabletAction::None: return QStringLiteral("Desactivado");
    case TabletAction::Undo: return QStringLiteral("Deshacer");
    case TabletAction::Redo: return QStringLiteral("Rehacer");
    case TabletAction::Pen: return QStringLiteral("Lápiz");
    case TabletAction::Highlighter: return QStringLiteral("Resaltador");
    case TabletAction::Eraser: return QStringLiteral("Borrador");
    case TabletAction::HoldEraser: return QStringLiteral("Borrador mientras se pulsa");
    case TabletAction::LastWriteTool: return QStringLiteral("Volver a escribir");
    case TabletAction::RightClickMenu: return QStringLiteral("Clic derecho");
    case TabletAction::Lasso: return QStringLiteral("Lazo");
    case TabletAction::Select: return QStringLiteral("Seleccionar");
    case TabletAction::Shapes: return QStringLiteral("Figuras");
    case TabletAction::Polyline: return QStringLiteral("Polilínea");
    case TabletAction::Hand: return QStringLiteral("Mover la hoja");
    case TabletAction::Laser: return QStringLiteral("Puntero láser");
    case TabletAction::NextPage: return QStringLiteral("Página siguiente");
    case TabletAction::PrevPage: return QStringLiteral("Página anterior");
    }
    return QStringLiteral("Ninguna");
}

// Botones del lápiz y de la tableta: nombre de la fila, clave guardada y acción de fábrica.
struct ButtonSpec {
    const char* id;
    const char* name;
    TabletAction action;
};
const ButtonSpec kPadButtons[4] = {
    {"pad0", "Botón 1", TabletAction::Undo},
    {"pad1", "Botón 2", TabletAction::Redo},
    {"pad2", "Botón 3", TabletAction::Lasso},
    {"pad3", "Botón 4", TabletAction::LastWriteTool},
};

// La calculadora necesita un componente aparte (ONNX Runtime): sin él, encenderla no haría nada.
bool calculatorInstalled() {
    const QStringList libs = buildOrtLibraryCandidates();
    return std::any_of(libs.cbegin(), libs.cend(), [](const QString& path) {
        return QFileInfo(path).isAbsolute() && QFileInfo::exists(path);
    });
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
    connect(m_form, &EditorForm::segmentPicked, this, [this](const QString& id, int index) {
        constexpr ToolbarDockMode kSegOrder[4] = {
            ToolbarDockMode::Top, ToolbarDockMode::Float, ToolbarDockMode::Left, ToolbarDockMode::Right
        };
        if (id == QLatin1String("cursor") && m_canvas)
            m_canvas->setCursorStyle(index);
        else if (id == QLatin1String("smooth") && m_canvas)
            m_canvas->setStabilizer(kStabilizerPresetValues[size_t(index)]);
        else if (id == QLatin1String("pressure") && m_canvas)
            m_canvas->setPressureSensitivity(kPressurePresetValues[size_t(index)]);
        else if (id == QLatin1String("calcFormat"))
            writeAppSetting(QStringLiteral("ink/smartCalcFraction"), index == 0);
        else if (id == QLatin1String("theme")) {
            saveThemeMode(std::clamp(index, 0, 1));
            emit themeModeChanged(std::clamp(index, 0, 1));
        }
        else if (id == QLatin1String("dockPos")) {
            m_dockMode = kSegOrder[std::clamp(index, 0, 3)];
            emit dockModeChanged(m_dockMode);
        } else if (id == QLatin1String("optsPos")) {
            emit optionsModeChanged(kSegOrder[std::clamp(index, 0, 3)]);
        } else if (id == QLatin1String("openDocs")) {
            emit openDocsModeChanged(std::clamp(index, 0, 1));
        }
        rebuild();
    });
}

void EditorSettingsModal::applyEditorTheme(bool dark) {
    EditorSheet::applyEditorTheme(dark);
    m_form->applyEditorTheme(dark);
    m_backBtn->applyEditorTheme(dark);
    rebuild();
}

void EditorSettingsModal::layoutBody(const QRect& body) {
    const int nav = body.width() >= 700 ? 216 : 50; // sin sitio, solo los iconos
    m_nav->setGeometry(14, body.top(), nav, body.height());
    const int left = 14 + nav + 22;
    m_form->setGeometry(left, body.top(), body.width() - left, body.height());
}

void EditorSettingsModal::openSection(const QString& section) {
    m_section = section;
    m_captureTool = -1;
    m_button.clear();
    rebuild(false);
    openSheet();
}

void EditorSettingsModal::syncFromCanvas(CanvasWidget* canvas, ToolbarDockMode dockMode) {
    m_canvas = canvas;
    m_dockMode = dockMode;
}

bool EditorSettingsModal::goBack() {
    if (m_button.isEmpty())
        return false;
    m_button.clear();
    rebuild(false);
    return true;
}

TabletAction EditorSettingsModal::buttonAction(const QString& button) const {
    if (button == QLatin1String("upper"))
        return m_canvas ? m_canvas->stylusUpperAction() : TabletAction::None;
    if (button == QLatin1String("lower"))
        return m_canvas ? m_canvas->stylusLowerAction() : TabletAction::None;
    const int i = std::clamp(button.mid(3).toInt(), 0, 3);
    return tabletActionFrom(readAppSetting(QStringLiteral("tablet/padButton%1").arg(i)), kPadButtons[i].action);
}

void EditorSettingsModal::setButtonAction(const QString& button, TabletAction action) {
    if (button.startsWith(QLatin1String("pad"))) {
        writeAppSetting(QStringLiteral("tablet/padButton%1").arg(button.mid(3)), int(action));
        emit padActionsChanged();
    } else if (m_canvas && button == QLatin1String("upper")) {
        m_canvas->setStylusUpperAction(action);
    } else if (m_canvas) {
        m_canvas->setStylusLowerAction(action);
    }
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

    if (!m_button.isEmpty()) {
        const TabletAction now = buttonAction(m_button);
        title(QStringLiteral("Al apretarlo"));
        for (int a = int(TabletAction::None); a <= int(TabletAction::PrevPage); ++a)
            if (isTabletAction(a))
                check(QStringLiteral("act%1").arg(a), tabletActionName(TabletAction(a)), now == TabletAction(a));
        return rows;
    }
    if (m_section == QLatin1String("lapiz")) {
        title(QStringLiteral("Al dibujar"));
        toggle(QStringLiteral("hold"), QStringLiteral("Figura perfecta al mantener"), m_canvas && m_canvas->holdToShapeEnabled());
        note(QStringLiteral("Deja quieto el lápiz al final y tu trazo se vuelve recta, círculo, triángulo o cuadrado."));
        toggle(QStringLiteral("guides"), QStringLiteral("Líneas guía al mover"), m_canvas && m_canvas->smartGuidesEnabled());
        rows.append(Row{Row::Gap});
        segments(QStringLiteral("smooth"), QStringLiteral("Suavizado"), {QStringLiteral("Poco"), QStringLiteral("Normal"), QStringLiteral("Mucho")},
                 m_canvas ? stabilizerPresetIndex(m_canvas->stabilizer()) : 1);
        segments(QStringLiteral("pressure"), QStringLiteral("Presión de la pluma"), {QStringLiteral("Suave"), QStringLiteral("Normal"), QStringLiteral("Firme")},
                 m_canvas ? pressurePresetIndex(m_canvas->pressureSensitivity()) : 1);
#ifdef Q_OS_ANDROID
        rows.append(Row{Row::Gap});
        rows.append({Row::Link, QStringLiteral("lower"), QStringLiteral("Botón del lápiz"), tabletActionName(buttonAction(QStringLiteral("lower")))});
        toggle(QStringLiteral("palm"), QStringLiteral("Solo escribe el lápiz"), m_canvas && m_canvas->palmRejectionEnabled());
        note(QStringLiteral("Con esto apagado también puedes dibujar con el dedo."));
        title(QStringLiteral("Con los dedos"));
        static constexpr const char* kGestures[][2] = {
            {"Mover la hoja", "Un dedo"}, {"Acercar o alejar", "Pellizco"},
            {"Deshacer", "Toque con dos dedos"}, {"Rehacer", "Toque con tres dedos"}, {"Abrir el menú", "Un dedo quieto"}};
        for (const auto& gesture : kGestures)
            rows.append({Row::Info, {}, QString::fromUtf8(gesture[0]), QString::fromUtf8(gesture[1])});
#else
        title(QStringLiteral("Botones del lápiz"));
        rows.append({Row::Link, QStringLiteral("upper"), QStringLiteral("Botón de arriba"), tabletActionName(buttonAction(QStringLiteral("upper")))});
        rows.append({Row::Link, QStringLiteral("lower"), QStringLiteral("Botón de abajo"), tabletActionName(buttonAction(QStringLiteral("lower")))});
        toggle(QStringLiteral("eraserTip"), QStringLiteral("Borrar con la goma trasera"), m_canvas && m_canvas->stylusEraserTipEnabled());
        rows.append(Row{Row::Gap});
        segments(QStringLiteral("cursor"), QStringLiteral("Puntero"), {QStringLiteral("Lápiz"), QStringLiteral("Aro"), QStringLiteral("Cruz")},
                 m_canvas ? m_canvas->cursorStyle() : 0);
        toggle(QStringLiteral("palm"), QStringLiteral("Ignorar la palma"), m_canvas && m_canvas->palmRejectionEnabled());
        title(QStringLiteral("Botones de la tableta"));
        for (const ButtonSpec& b : kPadButtons)
            rows.append({Row::Link, QString::fromLatin1(b.id), QString::fromUtf8(b.name),
                         tabletActionName(buttonAction(QString::fromLatin1(b.id)))});
#endif
    } else if (m_section == QLatin1String("calculadora")) {
        title(QStringLiteral("Operaciones escritas a mano"));
        toggle(QStringLiteral("calc"), QStringLiteral("Resolver al escribir «=»"), m_canvas && m_canvas->smartCalcEnabled());
        segments(QStringLiteral("calcFormat"), QStringLiteral("Resultado"), {QStringLiteral("Fracción"), QStringLiteral("Decimal")},
                 readAppSetting(QStringLiteral("ink/smartCalcFraction"), false).toBool() ? 0 : 1);
        note(QStringLiteral("Con Fracción verás 3/4 o √2/2 cuando el resultado sea exacto."));
    } else if (m_section == QLatin1String("barra")) {
        auto dockToSeg = [](ToolbarDockMode m) {
            switch (m) {
            case ToolbarDockMode::Top: return 0;
            case ToolbarDockMode::Float: return 1;
            case ToolbarDockMode::Left: return 2;
            case ToolbarDockMode::Right: return 3;
            }
            return 0;
        };
        const QStringList sides = {QStringLiteral("Arriba"), QStringLiteral("Abajo"),
                                   QStringLiteral("Izquierda"), QStringLiteral("Derecha")};
        const auto options = ToolbarDockMode(std::clamp(readAppSetting(QStringLiteral("toolbar/optionsMode"), int(ToolbarDockMode::Float)).toInt(), 0, 3));
        title(QStringLiteral("Tema"));
        segments(QStringLiteral("theme"), QStringLiteral("Modo"), {QStringLiteral("Claro"), QStringLiteral("Oscuro")}, savedThemeMode());
        title(QStringLiteral("Documentos abiertos"));
        segments(QStringLiteral("openDocs"), QStringLiteral("Mostrar arriba"),
                 {QStringLiteral("Solo el actual"), QStringLiteral("Todos")},
                 std::clamp(readAppSetting(QStringLiteral("toolbar/openDocsMode"), 0).toInt(), 0, 1));
        note(QStringLiteral("Con «Solo el actual», toca el nombre para cambiar de documento. Con dos toques le pones otro nombre."));
        title(QStringLiteral("Dónde va cada barra"));
        segments(QStringLiteral("dockPos"), QStringLiteral("Herramientas"), sides, dockToSeg(m_dockMode));
        segments(QStringLiteral("optsPos"), QStringLiteral("Lápices y opciones"), sides, dockToSeg(options));
        note(QStringLiteral("También puedes llevarlas a otro borde tirando de su rayita gris."));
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
            rows.append({Row::Action, QStringLiteral("keysReset"), QStringLiteral("Volver a los de siempre")});
        title(QStringLiteral("Siempre iguales"));
        static constexpr const char* kFixed[][2] = {
            {"Tomar un lápiz del estuche", "1 a 7"}, {"Buscar en Elementos", "Ctrl K"},
            {"Exportar", "Ctrl E"}, {"Copiar", "Ctrl C"}, {"Pegar", "Ctrl V"}, {"Agrupar", "Ctrl G"}, {"Deshacer", "Ctrl Z"}, {"Rehacer", "Ctrl Y"}};
        for (const auto& fixed : kFixed)
            rows.append({Row::Key, {}, QString::fromUtf8(fixed[0]), QString::fromLatin1(fixed[1])});
    }
    return rows;
}

void EditorSettingsModal::rebuild(bool keepScroll) {
    using Entry = SettingsNav::Entry;
    QVector<Entry> entries = {
        {QStringLiteral("lapiz"), shortcuts::kKeyboard ? QStringLiteral("Lápiz y tableta") : QStringLiteral("Lápiz y dedos"), QStringLiteral("pen"), QStringLiteral("ui")},
    };
    if (calculatorInstalled() || (m_canvas && m_canvas->smartCalcEnabled()))
        entries.append({QStringLiteral("calculadora"), QStringLiteral("Calculadora"), QStringLiteral("calc"), QStringLiteral("folder")});
    entries.append({QStringLiteral("barra"), QStringLiteral("Tema y barras"), QStringLiteral("side"), QStringLiteral("ui")});
    if (shortcuts::kKeyboard)
        entries.append({QStringLiteral("atajos"), QStringLiteral("Atajos"), QStringLiteral("bolt"), QStringLiteral("folder")});
    if (std::none_of(entries.cbegin(), entries.cend(), [this](const Entry& e) { return e.key == m_section; }))
        m_section = QStringLiteral("lapiz");
    m_nav->setEntries(entries, m_section, m_pal);
    m_backBtn->setVisible(!m_button.isEmpty());
    QString name = QStringLiteral("Ajustes");
    if (m_button == QLatin1String("upper"))
        name = QStringLiteral("Botón de arriba");
    else if (m_button == QLatin1String("lower"))
        name = QStringLiteral("Botón de abajo");
    else if (!m_button.isEmpty())
        name = QStringLiteral("Botón %1 de la tableta").arg(m_button.mid(3).toInt() + 1);
    setSheetTitle(name);
    m_form->setRows(sectionRows(), keepScroll);
}

void EditorSettingsModal::onTapped(const QString& id) {
    if (id.startsWith(QLatin1String("act"))) {
        setButtonAction(m_button, TabletAction(id.mid(3).toInt()));
        goBack();
    } else if (id.startsWith(QLatin1String("opts"))) {
        emit optionsModeChanged(ToolbarDockMode(id.mid(4).toInt()));
        rebuild();
    } else if (id.startsWith(QLatin1String("dock"))) {
        m_dockMode = ToolbarDockMode(id.mid(4).toInt());
        emit dockModeChanged(m_dockMode);
        rebuild();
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

void EditorSettingsModal::onToggled(const QString& id, bool on) {
    if (!m_canvas)
        return;
    if (id == QLatin1String("hold")) m_canvas->setHoldToShapeEnabled(on);
    else if (id == QLatin1String("guides")) m_canvas->setSmartGuidesEnabled(on);
    else if (id == QLatin1String("calc")) m_canvas->setSmartCalcEnabled(on);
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
    m_captureTool = -1;
    EditorSheet::hideEvent(event);
}

void EditorSettingsModal::keyPressEvent(QKeyEvent* event) {
    if (m_captureTool < 0) {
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
