#include "ui/editor/EditorToolsBar.h"

#include "ui/CanvasWidget.h"
#include "ui/ToolShortcuts.h"
#include "ui/UiIcons.h"

#include <QPainter>

namespace finily {

namespace {
struct ToolSpec {
    ToolType tool;
    const char* icon;
    const char* shortcut; // su nombre y su tecla, en shortcuts::kTools
    bool newGroup;
};
constexpr ToolSpec kBarTools[] = {
    {ToolType::Select, "sel", "select", false},
    {ToolType::Pen, "pen", "pen", true},
    {ToolType::Highlighter, "hl", "highlighter", false},
    {ToolType::Eraser, "er", "eraser", false},
    {ToolType::Fill, "fill", "fill", false},
    {ToolType::Shape, "shapes", "shape", true},
    {ToolType::Text, "text", "text", false},
    {ToolType::Laser, "laser", "laser", true},
};
const QString kElements = QStringLiteral("elements");
const QString kShow = QStringLiteral("show"); // solo en clase

// Lazo y Mover son otra forma de Tocar; Polilínea, una figura.
ToolType barToolFor(ToolType tool) {
    switch (tool) {
    case ToolType::Lasso:
    case ToolType::Hand: return ToolType::Select;
    case ToolType::Polyline: return ToolType::Shape;
    case ToolType::Ballpoint: return ToolType::Pen;
    default: return tool;
    }
}

QString shortcutTip(const QString& id) {
    for (int i = 0; i < shortcuts::kToolCount; ++i)
        if (id == QLatin1String(shortcuts::kTools[i].id))
            return shortcuts::withKey(QString::fromUtf8(shortcuts::kTools[i].name), shortcuts::toolKey(i));
    return {};
}
} // namespace

EditorToolsBar::EditorToolsBar(CanvasWidget* canvas, QWidget* parent)
    : EditorBar(parent), m_canvas(canvas) {}

QString EditorToolsBar::toolKeyName(ToolType tool) {
    if (tool == ToolType::Show)
        return kShow;
    for (const ToolSpec& spec : kBarTools)
        if (spec.tool == barToolFor(tool))
            return QString::fromLatin1(spec.icon);
    return {};
}

QVector<EditorDropdownItem> EditorToolsBar::toolMenu(ToolType now, bool inClass) {
    QVector<EditorDropdownItem> items;
    for (const ToolSpec& spec : kBarTools) {
        if (spec.tool == ToolType::Laser)
            items.append({kElementsId, tr("Elementos"), {}, kElements});
        EditorDropdownItem item{int(spec.tool), {}, {}, QString::fromLatin1(spec.icon)};
        for (const auto& tool : shortcuts::kTools)
            if (QLatin1String(tool.id) == QLatin1String(spec.shortcut))
                item.label = QString::fromUtf8(tool.name);
        item.checked = spec.tool == barToolFor(now);
        items.append(item);
    }
    if (inClass) {
        EditorDropdownItem show{int(ToolType::Show), tr("Mostrar"), {}, kShow};
        show.checked = now == ToolType::Show;
        items.append(show);
    }
    return items;
}

void EditorToolsBar::setElementsOpen(bool open) {
    if (std::exchange(m_elementsOpen, open) != open)
        rebuild(side());
}

QVector<EditorBar::Item> EditorToolsBar::build(bool) {
    const ToolType now = barToolFor(m_canvas->tool());
    const auto button = [this](const QString& icon, const QString& shortcut, const QColor& background) {
        Item it;
        it.key = icon;
        it.length = 44.0;
        it.tip = shortcutTip(shortcut);
        it.onColor = background;
        it.on = background.isValid();
        const QColor ink = !background.isValid() ? m_pal.text
            : 0.299 * background.red() + 0.587 * background.green() + 0.114 * background.blue() > 150.0
            ? QColor(0x16, 0x16, 0x1A) : QColor(Qt::white);
        it.paint = [icon, ink](QPainter& p, const QRectF& r, bool) {
            paintUiIcon(&p, QRectF(r.center() - QPointF(11.5, 11.5), QSizeF(23.0, 23.0)), icon, ink);
        };
        return it;
    };
    QVector<Item> items;
    for (const ToolSpec& spec : kBarTools) {
        QColor background;
        if (spec.tool == now) {
            const bool inks = now == ToolType::Pen || now == ToolType::Highlighter || now == ToolType::Fill || now == ToolType::Laser;
            background = inks ? inkOnPanel(m_canvas->toolColor(now), m_pal) : m_pal.text; // negro sobre la barra oscura no se vería
        }
        Item it = button(QString::fromLatin1(spec.icon), QString::fromLatin1(spec.shortcut), background);
        it.newGroup = spec.newGroup;
        it.tap = [this, tool = spec.tool](const QRect&) { emit toolSelected(tool); };
        if (spec.tool == ToolType::Laser) { // Elementos va antes, con Figuras y Texto
            Item elements = button(kElements, QStringLiteral("stickers"), {});
            elements.on = m_elementsOpen;
            elements.tip = tr("Elementos: fórmulas, stickers, sellos e imágenes");
            elements.tap = [this](const QRect&) { emit elementsToggled(); };
            items.append(elements);
        }
        items.append(it);
    }
    if (m_canvas->isAudienceWatching()) { // siempre azul, como los números de lo que aparece
        Item show = button(kShow, {}, now == ToolType::Show ? m_pal.selectionBlue : QColor());
        show.newGroup = true;
        show.tip = tr("Mostrar: toca en la hoja lo que quieres que aparezca");
        if (!show.on)
            show.paint = [blue = m_pal.selectionBlue](QPainter& p, const QRectF& r, bool) {
                paintUiIcon(&p, QRectF(r.center() - QPointF(11.5, 11.5), QSizeF(23.0, 23.0)), kShow, blue);
            };
        show.tap = [this](const QRect&) { emit toolSelected(ToolType::Show); };
        items.append(show);
    }
    return items;
}

} // namespace finily
