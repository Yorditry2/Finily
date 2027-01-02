#include "ui/ToolShortcuts.h"
#include "ui/editor/EditorOptionsBar.h"

#include "ui/editor/EditorToolsBar.h"

#include "core/FontCatalog.h"
#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/MathOcrEngine.h"
#include "ui/UiIcons.h"
#include "ui/WidthScale.h"
#include "ui/editor/EditorPenDrawing.h"
#include "ui/editor/EditorToolPanels.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>
#include <utility>

namespace finily {

namespace {
const QString kPenKeys[2] = {QStringLiteral("pen/pens"), QStringLiteral("pen/markers")};
const qreal kPenLength = tabletUi() ? 34.0 : 36.0, kPenLow = tabletUi() ? 11.0 : 15.0, kPenHigh = tabletUi() ? 4.0 : 2.0;

EditorSliderSpec stepSpec(int step, int factory, std::function<void(int, bool)> set) {
    constexpr double kLast = widthscale::kSteps - 1;
    return {widthscale::kSteps, factory, (step - 1) / kLast,
            [set = std::move(set)](double v, bool finished) { set(1 + int(std::lround(v * kLast)), finished); }};
}

bool sameToTheEye(const QColor& a, const QColor& b) {
    return std::abs(a.red() - b.red()) < 9 && std::abs(a.green() - b.green()) < 9 && std::abs(a.blue() - b.blue()) < 9;
}

QString presetToText(const InkPreset& p) {
    return QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8").arg(p.tip).arg(p.color.name())
        .arg(p.widths[0]).arg(p.widths[1]).arg(p.widths[2]).arg(p.slot).arg(p.opacity).arg(int(p.straight));
}

std::optional<InkPreset> presetFromText(const QString& text, bool marker) {
    const QStringList f = text.split(QLatin1Char('|'));
    InkPreset p;
    p.marker = marker;
    p.color = QColor(f.value(1));
    if (f.size() != 8 || !p.color.isValid())
        return std::nullopt;
    p.tip = f.at(0).toInt();
    for (int i = 0; i < 3; ++i)
        p.widths[size_t(i)] = std::clamp(f.at(2 + i).toDouble(), 0.15, 200.0);
    p.slot = std::clamp(f.at(5).toInt(), 0, 2);
    p.opacity = std::clamp(f.at(6).toDouble(), 0.1, 1.0);
    p.straight = f.at(7).toInt() != 0;
    return p;
}

QString penName(const InkPreset& p) {
    if (p.marker)
        return p.straight ? QObject::tr("Resaltador recto") : QObject::tr("Resaltador");
    for (const PenSpec& spec : kPens)
        if (spec.tip == p.tip)
            return QString::fromUtf8(spec.name);
    return {};
}

QString colorName(const QColor& c) {
    const int h = c.hslHue();
    if (c.hslSaturation() < 45 || h < 0)
        return c.lightness() < 70 ? QObject::tr("negro") : c.lightness() > 225 ? QObject::tr("blanco") : QObject::tr("gris");
    constexpr std::pair<int, const char*> kHues[] = {{15, "rojo"}, {42, "naranja"}, {66, "amarillo"}, {160, "verde"}, {190, "turquesa"},
                                                     {250, "azul"}, {290, "morado"}, {345, "rosa"}, {360, "rojo"}};
    return QString::fromUtf8(std::find_if(std::begin(kHues), std::end(kHues), [h](const auto& e) { return h < e.first; })->second);
}

widthscale::Family familyOf(const InkPreset& p) {
    return p.marker ? widthscale::Family::Highlighter : widthscale::Family::Pen;
}

// Su sitio entre los lápices de trabajo: uno de cada tipo.
int kindOf(const InkPreset& p) {
    if (p.marker)
        return p.straight;
    const auto* at = std::find_if(std::begin(kPens), std::end(kPens), [&p](const PenSpec& spec) { return spec.tip == p.tip; });
    return at == std::end(kPens) ? 0 : int(at - std::begin(kPens));
}

QString describe(const InkPreset& p) {
    return QObject::tr("%1 · %2 · grosor %3").arg(penName(p), colorName(p.color)).arg(widthscale::stepOf(familyOf(p), p.widths[size_t(p.slot)]));
}

void paintShadeSample(QPainter& p, const QRectF& box, ShadePattern pattern, const QColor& line) {
    const QColor ink(0x8E, 0x8E, 0x93);
    QPainterPath shape;
    shape.addRoundedRect(box, 6.0, 6.0);
    p.save();
    p.setClipPath(shape, Qt::IntersectClip);
    if (pattern == ShadePattern::Solid) {
        p.fillPath(shape, ink);
    } else if (pattern == ShadePattern::Diagonal) {
        p.setPen(QPen(ink, 1.2));
        for (qreal d = -20.0; d < 20.0; d += 5.0)
            p.drawLine(box.bottomLeft() + QPointF(d, 0.0), box.bottomLeft() + QPointF(d + 20.0, -20.0));
    } else {
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        for (int row = 0; row < 5; ++row)
            for (int col = 0; col < 5; ++col)
                p.drawEllipse(box.topLeft() + QPointF(2.0 + col * 5.0 + (row % 2) * 2.5, 2.0 + row * 3.7), 0.95, 0.95);
    }
    p.restore();
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(line, 1.0));
    p.drawPath(shape);
}
} // namespace

EditorOptionsBar::EditorOptionsBar(CanvasWidget* canvas, EditorShapesPanel* shapes, QWidget* parent)
    : EditorBar(parent), m_canvas(canvas), m_shapes(shapes) {
    const auto field = [this](int maxLength) {
        auto* edit = new EditorLineEdit(this);
        edit->setMaxLength(maxLength);
        edit->setAlignment(Qt::AlignCenter);
        edit->hide();
        return edit;
    };
    m_size = field(5);
    m_function = field(80);
    m_label = field(12);
    connect(m_size, &QLineEdit::editingFinished, this, [this] {
        bool ok = false;
        QString s = m_size->text().trimmed();
        s.replace(u',', u'.');
        const double size = s.toDouble(&ok);
        if (m_size->isModified() && ok)
            pickTextSize(size);
        m_size->setModified(false);
        QTimer::singleShot(0, this, [this] {
            if (m_size->hasFocus())
                m_canvas->isInlineTextEditing() ? m_canvas->focusInlineTextEditor() : m_canvas->setFocus();
            rebuild(side()); // el tamaño que quedó de verdad
        });
    });
    // Si se esconde es que ya hay otra cosa elegida: lo escrito no era para ella.
    const auto typedIn = [](EditorLineEdit* edit) {
        const bool typed = edit->isModified() && edit->isVisible();
        edit->setModified(false);
        return typed;
    };
    connect(m_function, &QLineEdit::editingFinished, this, [this, typedIn] {
        if (typedIn(m_function))
            m_canvas->setSelectedAxesFunction(m_function->text());
    });
    connect(m_label, &QLineEdit::editingFinished, this, [this, typedIn] {
        if (!typedIn(m_label))
            return;
        SelectionStyle s;
        s.label = m_label->text().trimmed();
        setSelection(s);
    });
    for (int i = 0; i < 2; ++i) {
        m_liftAnim[size_t(i)] = new QVariantAnimation(this);
        m_liftAnim[size_t(i)]->setDuration(tokens::motion::Slide);
        m_liftAnim[size_t(i)]->setEasingCurve(tokens::motion::easeOut());
        connect(m_liftAnim[size_t(i)], &QVariantAnimation::valueChanged, this, [this] { update(); });
    }
    m_savePens = new QTimer(this);
    m_savePens->setSingleShot(true);
    m_savePens->setInterval(400);
    connect(m_savePens, &QTimer::timeout, this, &EditorOptionsBar::savePens);
    loadPens();
}

EditorOptionsBar::~EditorOptionsBar() {
    if (m_savePens->isActive())
        savePens();
}

void EditorOptionsBar::applyEditorTheme(bool dark) {
    EditorBar::applyEditorTheme(dark);
    for (EditorLineEdit* edit : {m_size, m_function, m_label}) {
        edit->setStyleSheet(QStringLiteral("QLineEdit { background: %1; color: %2; border: none; border-radius: 10px; padding: 0 4px;"
                                           " selection-background-color: rgba(10,132,255,0.24); selection-color: %2; }"
                                           "QLineEdit:hover, QLineEdit:focus { background: %3; }")
                                .arg(edit == m_size ? QStringLiteral("transparent") : m_pal.fill1.name(QColor::HexArgb), m_pal.text.name(),
                                     m_pal.fill2.name(QColor::HexArgb)));
        edit->setFont(editorTabularFont(15.0, QFont::DemiBold));
    }
}

void EditorOptionsBar::syncFromCanvas(ToolbarDockMode side) {
    if (m_tool != m_canvas->tool()) {
        wake();
        rest();
    }
    m_tool = m_canvas->tool();
    rememberPen();
    rebuild(side);
}

void EditorOptionsBar::showSliding() {
    rebuild(side());
}

// ---------------- Los lápices ----------------

void EditorOptionsBar::loadPens() {
    for (const int kind : {0, 1}) {
        const size_t k = size_t(kind);
        const ToolType tool = kind ? ToolType::Highlighter : ToolType::Pen;
        const InkPreset now = m_canvas->inkPreset(tool);
        const auto palette = m_canvas->toolPalette(tool);
        for (int i = 0; i < (kind ? 2 : int(std::size(kPens))); ++i) {
            InkPreset pen = now;
            pen.straight = kind && i == 1;
            pen.tip = kind ? now.tip : kPens[i].tip;
            pen.widths = widthscale::factoryWidths(familyOf(pen), pen.tip);
            pen.slot = 1;
            constexpr const char* kInks[] = {"#18181b", "#2563eb", "#dc2626"};
            pen.color = kind ? palette.value(i, now.color) : QColor(QLatin1String(kInks[i]));
            m_pens[k].append(pen);
        }
        for (const QString& text : readAppSetting(kPenKeys[kind]).toStringList())
            if (const auto pen = presetFromText(text, kind == 1))
                m_pens[k][kindOf(*pen)] = *pen;
        m_pen[k] = kindOf(now);
        m_pens[k][m_pen[k]] = now;
    }
}

void EditorOptionsBar::savePens() const {
    for (const int kind : {0, 1}) {
        QStringList out;
        for (const InkPreset& pen : m_pens[size_t(kind)])
            out.append(presetToText(pen));
        writeAppSetting(kPenKeys[kind], out);
    }
}

void EditorOptionsBar::rememberPen() {
    if (m_tool != ToolType::Pen && m_tool != ToolType::Highlighter)
        return;
    const InkPreset now = m_canvas->inkPreset(m_tool);
    m_pen[now.marker] = kindOf(now);
    if (InkPreset& pen = m_pens[now.marker][m_pen[now.marker]]; now != pen) {
        pen = now;
        m_savePens->start();
    }
}

void EditorOptionsBar::usePen(int index) {
    const bool marker = m_canvas->tool() == ToolType::Highlighter;
    const auto& pens = m_pens[marker];
    if (index < 0 || index >= pens.size())
        return;
    liftPen(std::exchange(m_pen[marker], index), index);
    savePens();
    m_canvas->useInkPreset(InkPreset(pens.at(index)));
}

// Cada lápiz toma el color que está en su mismo sitio.
void EditorOptionsBar::choosePalette(ToolType tool, const QVector<QColor>& palette) {
    if (tool == ToolType::Pen || tool == ToolType::Highlighter) {
        const auto before = m_canvas->toolPalette(tool).mid(0, 5);
        for (InkPreset& pen : m_pens[tool == ToolType::Highlighter])
            for (int i = 0; i < std::min(before.size(), palette.size()); ++i)
                if (before.at(i).rgb() == pen.color.rgb()) {
                    pen.color = palette.at(i);
                    break;
                }
        m_savePens->start();
    }
    m_canvas->setToolPalette(tool, palette);
}

void EditorOptionsBar::liftPen(int from, int to) {
    if (from == to)
        return;
    m_lifting = {to, from};
    for (int i = 0; i < 2; ++i) {
        m_liftAnim[size_t(i)]->stop();
        m_liftAnim[size_t(i)]->setStartValue(i == 0 ? 0.0 : 1.0);
        m_liftAnim[size_t(i)]->setEndValue(i == 0 ? 1.0 : 0.0);
        m_liftAnim[size_t(i)]->start();
    }
}

// Todo para escribir: los lápices, grosor y color.
EditorOptionsBar::Items EditorOptionsBar::penItems(bool roomy) {
    const bool marker = m_tool == ToolType::Highlighter;
    const auto& pens = m_pens[marker];
    Items items;
    for (int i = 0; i < pens.size(); ++i) {
        const InkPreset pen = pens.at(i);
        const bool on = i == m_pen[marker];
        Item it;
        it.key = QStringLiteral("pen%1").arg(i);
        it.length = kPenLength;
        it.look = Look::Bare;
        it.on = on;
        it.tip = describe(pen);
        const QColor ink = marker ? pen.color : resolveAdaptableInkColor(pen.color, m_canvas->isCurrentSheetDark());
        it.paint = [this, pen, ink, on, i](QPainter& p, const QRectF& r, bool hovered) {
            qreal lift = on ? 1.0 : 0.0;
            for (size_t k = 0; k < 2; ++k)
                if (m_lifting[k] == i && m_liftAnim[k]->state() == QAbstractAnimation::Running)
                    lift = m_liftAnim[k]->currentValue().toReal();
            const qreal top = kPenLow + (kPenHigh - kPenLow) * lift - (hovered && !on ? 3.0 : 0.0);
            QPainterPath card;
            const qreal round = seat() == Seat::Loose ? cornerRadius() / scale() - 1.0 : 0.0; // se pinta a escala
            card.addRoundedRect(QRectF(QPointF(), QSizeF(size()) / scale()).adjusted(1.0, 1.0, -1.0, -1.0), round, round);
            p.setClipPath(card);
            // La punta siempre mira al interior de la hoja.
            p.translate(r.center());
            if (side() == ToolbarDockMode::Left)
                p.rotate(90.0);
            else if (side() == ToolbarDockMode::Right)
                p.rotate(-90.0);
            else if (side() == ToolbarDockMode::Top)
                p.rotate(180.0);
            p.translate(-15.0, -inner() * 0.5 + top);
            paintInkPreset(p, pen, ink, m_dark);
        };
        it.tap = [this, i](const QRect&) {
            emit popoversShouldClose();
            usePen(i);
        };
        items.append(it);
    }
    addGroup(items, widthDots());
    addGroup(items, toolColors());
    if (marker)
        addGroup(items, {slider(QStringLiteral("opacity"), tr("Opacidad"), roomy, (pens.at(m_pen[marker]).opacity - 0.15) / 0.75,
                                [this](double v, bool) { m_canvas->setHighlighterOpacity(0.15 + v * 0.75); })});
    return items;
}

// ---------------- Piezas que se repiten ----------------

void EditorOptionsBar::addGroup(Items& to, Items group) const {
    if (group.isEmpty())
        return;
    group.first().newGroup = !to.isEmpty();
    to += group;
}

EditorBar::Item EditorOptionsBar::typed(EditorLineEdit* field, qreal length, const QString& text) {
    Item it;
    it.key = QStringLiteral("typed");
    it.length = length;
    it.look = Look::Bare;
    it.field = field;
    if (!(field->hasFocus() && field->isModified())) // no se pisa lo que se está escribiendo
        field->setText(text);
    return it;
}

void EditorOptionsBar::setSelection(const SelectionStyle& style, bool live) {
    m_canvas->setSelectionStyle(style, live);
}

EditorBar::Item EditorOptionsBar::glyph(const QString& key, const QString& tip, bool on, std::function<void()> tap,
                                        std::function<void(QPainter&, const QRectF&, const QColor&)> paint) {
    Item it = icon(key, {}, tip, on, std::move(tap));
    it.paint = [this, on, paint = std::move(paint)](QPainter& p, const QRectF& r, bool) {
        paint(p, QRectF(r.center() - QPointF(11.0, 11.0), QSizeF(22.0, 22.0)), on ? m_pal.text : m_pal.text2);
    };
    return it;
}

EditorBar::Item EditorOptionsBar::slider(const QString& key, const QString& tip, bool roomy, double value,
                                         std::function<void(double, bool)> set) {
    if (!roomy) {
        Item it = icon(key, QStringLiteral("sliders"), tip, false, {}, QStringLiteral("editor"));
        it.tap = [this, value, set = std::move(set)](const QRect& anchor) { emit sliderRequested({0, 0, value, set}, anchor); };
        return it;
    }
    Item it;
    it.key = key;
    it.tip = tip;
    it.length = 108.0;
    it.look = Look::Bare;
    it.value = value;
    it.slide = [this, set = std::move(set)](double v, bool finished) {
        emit popoversShouldClose();
        set(v, finished);
    };
    it.paint = [this](QPainter& p, const QRectF& r, bool) {
        const QRectF track(r.left() + 6.0, r.center().y() - 8.0, r.width() - 12.0, 16.0);
        const QRectF pill = track.adjusted(0.0, 3.0, 0.0, -3.0);
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.fill2);
        p.drawRoundedRect(pill, 5.0, 5.0);
        QLinearGradient fade(track.topLeft(), track.topRight());
        QColor ink = m_tool == ToolType::Fill ? m_canvas->toolColor(ToolType::Fill) : m_pal.text2;
        ink.setAlphaF(0.22f);
        fade.setColorAt(0.0, ink);
        ink.setAlphaF(1.0f);
        fade.setColorAt(1.0, ink);
        p.setPen(QPen(m_pal.border, 1.0));
        p.setBrush(fade);
        p.drawRoundedRect(pill, 5.0, 5.0);
    };
    return it;
}

// El grosor de lo elegido, en los mismos diez pasos que los puntos.
EditorBar::Item EditorOptionsBar::widthSlider(bool roomy, bool marker, double width, std::function<void(double, bool)> set) {
    const auto family = marker ? widthscale::Family::Highlighter : widthscale::Family::Pen;
    const EditorSliderSpec spec = stepSpec(widthscale::stepOf(family, width), 0, [set = std::move(set), family](int step, bool finished) {
        set(widthscale::widthAt(family, step), finished);
    });
    m_widthKey = QStringLiteral("width");
    if (!roomy) {
        Item it = icon(m_widthKey, QStringLiteral("trazo"), tr("Grosor"), false, {});
        it.tap = [this, spec](const QRect& anchor) { emit sliderRequested(spec, anchor); };
        return it;
    }
    Item it;
    it.key = m_widthKey;
    it.tip = tr("Grosor");
    it.length = 150.0;
    it.look = Look::Bare;
    it.value = spec.value;
    it.steps = spec.steps;
    it.slide = [this, set = spec.set](double v, bool finished) {
        emit popoversShouldClose();
        set(v, finished);
    };
    return it;
}

// Tres atajos a la misma escala. also: qué más cambia con ellos (la figura recién dibujada).
EditorOptionsBar::Items EditorOptionsBar::widthDots(std::function<void(double, bool)> also) {
    const ToolType tool = m_tool;
    const auto family = widthscale::familyOf(tool);
    const auto widths = m_canvas->toolWidths(tool);
    const auto factory = widthscale::factorySteps(family, tool == ToolType::Pen ? m_canvas->penTip() : int(PenTip::Fountain));
    const int now = m_canvas->activeWidthSlot(tool);
    Items items;
    for (int i = 0; i < 3; ++i) {
        const int step = widthscale::stepOf(family, widths[size_t(i)]);
        Item it = icon(QStringLiteral("width%1").arg(i), {}, i == now ? tr("Toca otra vez para ajustarlo") : tr("Grosor"), i == now, {});
        if (i == now)
            m_widthKey = it.key;
        it.length = 36.0;
        it.paint = [this, radius = widthDotRadius(step), on = i == now](QPainter& p, const QRectF& r, bool) {
            p.setPen(Qt::NoPen);
            p.setBrush(on ? m_pal.text : m_pal.text2);
            p.drawEllipse(r.center(), radius, radius);
        };
        // Como los colores: tocarlo lo elige; tocar el que ya está elegido lo ajusta.
        it.tap = [this, tool, family, i, step, width = widths[size_t(i)], mark = factory[size_t(i)], also, on = i == now](const QRect& anchor) {
            if (!on) {
                emit popoversShouldClose();
                m_canvas->setToolWidthSlot(tool, i);
                if (also)
                    also(width, true);
                return;
            }
            emit sliderRequested(stepSpec(step, mark, [this, tool, family, also](int to, bool finished) {
                const double w = widthscale::widthAt(family, to);
                m_canvas->setToolFineWidth(tool, w, !finished);
                if (also)
                    also(w, finished);
            }), anchor);
        };
        items.append(it);
    }
    return items;
}

EditorBar::Item EditorOptionsBar::swatch(const QColor& color, bool on, int index) {
    Item it;
    it.key = on ? QStringLiteral("color-on") : QStringLiteral("color%1").arg(index);
    it.length = 34.0;
    it.look = Look::Bare;
    it.on = on;
    it.tip = on ? tr("Toca otra vez para cambiarlo") : tr("Color");
    it.paint = [this, color, on](QPainter& p, const QRectF& r, bool hovered) {
        const qreal radius = hovered && !on ? 12.0 : 11.0;
        paintEditorSwatch(p, QRectF(r.center() - QPointF(radius, radius), QSizeF(radius * 2.0, radius * 2.0)), color, on, m_pal);
    };
    return it;
}

EditorOptionsBar::Items EditorOptionsBar::colors(ToolType palette, const QColor& now,
                                                 std::function<void(int, const QColor&)> pick,
                                                 std::function<void(const QRect&)> change) {
    const bool adapt = palette != ToolType::Highlighter && palette != ToolType::Laser;
    QVector<QColor> shown = m_canvas->toolPalette(palette);
    int current = -1;
    for (int i = 0; i < shown.size(); ++i) {
        const QColor raw = shown.at(i);
        if (adapt)
            shown[i] = resolveAdaptableInkColor(raw, m_canvas->isCurrentSheetDark());
        if (current < 0 && now.isValid() && (sameToTheEye(raw, now) || sameToTheEye(shown.at(i), now)))
            current = i;
    }
    if (current < 0 && now.isValid()) { // uno que no está en la barra: se añade al final
        shown = shown.mid(0, 5);
        current = int(shown.size());
        shown.append(now);
    }
    Items items;
    for (int i = 0; i < shown.size(); ++i) {
        Item it = swatch(shown.at(i), i == current, i);
        if (i == current)
            it.tap = [change](const QRect& anchor) { change(anchor); };
        else
            it.tap = [pick, i, color = shown.at(i)](const QRect&) { pick(i, color); };
        items.append(it);
    }
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::toolColors() {
    const ToolType tool = m_tool;
    return colors(tool, m_canvas->toolPalette(tool).value(m_canvas->activeColorIndex(tool)),
                  [this, tool](int i, const QColor&) {
        emit popoversShouldClose();
        m_canvas->setToolColorIndex(tool, i);
        if (m_canvas->hasSelection()) { // lo recién dibujado sigue elegido: también se lo cambia
            SelectionStyle s;
            s.color = m_canvas->toolColor(tool);
            setSelection(s);
        }
    }, [this, tool](const QRect& anchor) { emit colorRequested(tool, anchor); });
}

EditorOptionsBar::Items EditorOptionsBar::selectionColors(const QColor& now) {
    const auto inPalette = [&](ToolType tool) {
        const auto palette = m_canvas->toolPalette(tool);
        return std::any_of(palette.cbegin(), palette.cend(), [&](const QColor& c) { return c.rgb() == now.rgb(); });
    };
    const ToolType palette = !inPalette(ToolType::Pen) && inPalette(ToolType::Highlighter) ? ToolType::Highlighter : ToolType::Pen;
    return colors(palette, now, [this](int, const QColor& color) {
        emit popoversShouldClose();
        m_canvas->setTextOrSelectionColor(color);
    }, [this](const QRect& anchor) { emit selectionColorRequested(anchor); });
}

EditorOptionsBar::Items EditorOptionsBar::patterns(std::optional<LinePattern> now) {
    Items items;
    for (const auto& [pattern, name] : {std::pair{LinePattern::Solid, tr("Línea continua")}, std::pair{LinePattern::Dashed, tr("Línea cortada")},
                                        std::pair{LinePattern::Dotted, tr("Línea punteada")}}) {
        items.append(glyph(QStringLiteral("line%1").arg(int(pattern)), name, now == pattern, [this, pattern] {
            if (m_canvas->hasSelection()) {
                SelectionStyle s;
                s.pattern = pattern;
                setSelection(s);
            }
            if (m_tool == ToolType::Shape || m_tool == ToolType::Polyline)
                m_canvas->setLinePattern(pattern);
        }, [pattern](QPainter& p, const QRectF& r, const QColor& color) {
            QPen pen(color, pattern == LinePattern::Dotted ? 2.6 : 2.0, Qt::SolidLine, Qt::RoundCap);
            if (pattern != LinePattern::Solid)
                pen.setDashPattern(pattern == LinePattern::Dashed ? QVector<qreal>{2.2, 2.6} : QVector<qreal>{0.05, 1.95});
            p.setPen(pen);
            p.drawLine(QPointF(r.left() + 2.0, r.center().y()), QPointF(r.right() - 2.0, r.center().y()));
        }));
    }
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::shades(std::optional<ShadePattern> now, std::function<void(ShadePattern)> pick) {
    Items items;
    for (const auto& [pattern, name] : {std::pair{ShadePattern::Solid, tr("Liso")}, std::pair{ShadePattern::Diagonal, tr("Rayas")},
                                        std::pair{ShadePattern::Dotted, tr("Puntos")}})
        items.append(glyph(QStringLiteral("shade%1").arg(int(pattern)), name, now == pattern, [pick, pattern] { pick(pattern); },
                           [pattern](QPainter& p, const QRectF& r, const QColor& color) {
            paintShadeSample(p, r.adjusted(1.0, 1.0, -1.0, -1.0), pattern, color);
        }));
    return items;
}

// ---------------- Según la herramienta ----------------

void EditorOptionsBar::setToolButton(bool shown) {
    if (std::exchange(m_toolButton, shown) != shown)
        rebuild(side());
}

QVector<EditorBar::Item> EditorOptionsBar::build(bool roomy) {
    Items items = toolItems(roomy);
    if (!m_toolButton)
        return items;
    Item tools = icon(QStringLiteral("tools"), EditorToolsBar::toolKeyName(m_canvas->tool()), tr("Herramientas"), true, {});
    tools.tap = [this](const QRect& anchor) { emit toolsRequested(anchor); };
    if (!items.isEmpty())
        items.first().newGroup = true;
    items.prepend(tools);
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::toolItems(bool roomy) {
    m_widthKey.clear();
    if (m_canvas->isDrawingPolyline()) {
        return {chip(QStringLiteral("finish"), QStringLiteral("check"), tr("Terminar"), true, [this] { m_canvas->finishActivePolyline(false); }),
                chip(QStringLiteral("close"), QStringLiteral("shp-pentagon"), tr("Cerrar la figura"), false,
                     [this] { m_canvas->finishActivePolyline(true); }, QStringLiteral("editor"))};
    }
    const bool drawing = m_tool == ToolType::Shape || m_tool == ToolType::Polyline;
    // Lo que se acaba de dibujar sigue elegido, pero con Figuras lo que se quiere es dibujar otra.
    const bool justDrawn = drawing && m_canvas->hasSelectedShape();
    if (!m_canvas->isInlineTextEditing() && m_canvas->hasSelection() && !justDrawn)
        return selectionItems(roomy);
    Items items;
    if (m_canvas->isInlineTextEditing() || m_tool == ToolType::Text)
        return textItems(roomy, m_canvas->inlineTextState().isLatex);
    switch (m_tool) {
    case ToolType::Pen:
    case ToolType::Highlighter:
        items = penItems(roomy);
        if (m_tool == ToolType::Pen) {
            const bool hwOn = m_canvas->handwritingConfig().autoEnabled;
            const QString hwTip = shortcuts::kKeyboard
                ? tr("Letra bonita · clic derecho para configurar")
                : tr("Letra bonita · mantén apretado para configurar");
            Item hw = icon(QStringLiteral("handwriting"), {}, hwTip, hwOn, {});
            hw.paint = [this, hwOn](QPainter& p, const QRectF& r, bool) {
                const QColor ink = hwOn ? m_pal.selectionBlue : m_pal.text2;
                p.setPen(ink);
                p.setFont(editorFont(13.5, QFont::DemiBold));
                p.drawText(r.adjusted(-1.0, 2.0, 0.0, 0.0), Qt::AlignCenter, QStringLiteral("Aa"));
                // Destello compacto arriba a la derecha.
                const QPointF sp(r.right() - 7.5, r.top() + 8.5);
                QPainterPath star;
                star.moveTo(sp.x(), sp.y() - 4.0);
                star.quadTo(sp.x(), sp.y(), sp.x() + 4.0, sp.y());
                star.quadTo(sp.x(), sp.y(), sp.x(), sp.y() + 4.0);
                star.quadTo(sp.x(), sp.y(), sp.x() - 4.0, sp.y());
                star.quadTo(sp.x(), sp.y(), sp.x(), sp.y() - 4.0);
                p.setPen(Qt::NoPen);
                p.setBrush(ink);
                p.drawPath(star);
            };
            hw.tap = [this, hwOn](const QRect&) {
                emit popoversShouldClose();
                HandwritingBeautifyConfig cfg = m_canvas->handwritingConfig();
                cfg.autoEnabled = !hwOn;
                const auto apply = [this, cfg] { m_canvas->setHandwritingConfig(cfg); };
                if (hwOn || cfg.mode != HandwritingMode::Font)
                    apply();
                else
                    m_canvas->whenReaderReady(OcrModelPack::TextLatin, apply);
            };
            hw.menu = [this](const QRect& anchor) { emit handwritingPanelRequested(anchor); };
            Items aiTools{hw};
            if (kMathOcrIncluded) {
                const bool fmOn = m_canvas->formulaAutoEnabled();
                Item fm = icon(QStringLiteral("formulaAuto"), {}, tr("Escribir fórmula (LaTeX)"), fmOn,
                               [this, fmOn] {
                                   if (fmOn)
                                       m_canvas->setFormulaAutoEnabled(false);
                                   else
                                       m_canvas->whenReaderReady(OcrModelPack::Math, [this] { m_canvas->setFormulaAutoEnabled(true); });
                               });
                fm.paint = [this, fmOn](QPainter& p, const QRectF& r, bool) {
                    paintUiIcon(&p, QRectF(r.center() - QPointF(11.0, 11.0), QSizeF(22.0, 22.0)),
                                QStringLiteral("sigma"), fmOn ? m_pal.selectionBlue : m_pal.text2);
                };
                aiTools.append(fm);
            }
            addGroup(items, aiTools);
        }
        break;
    case ToolType::Eraser: return eraserItems(roomy);
    case ToolType::Fill: return fillItems(roomy);
    case ToolType::Shape:
    case ToolType::Polyline: return shapeItems(roomy);
    case ToolType::Laser: return laserItems();
    case ToolType::Show: return items; // no tiene opciones
    default: return pointItems(roomy);
    }
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::eraserItems(bool roomy) {
    Items items, modes;
    for (const auto& [mode, art, name] : {std::tuple{EraserMode::Partial, "er-parte", tr("Partes")},
                                          std::tuple{EraserMode::Stroke, "er-trazo", tr("Trazo")},
                                          std::tuple{EraserMode::Area, "er-zona", tr("Rodear")}})
        modes.append(chip(QStringLiteral("erase%1").arg(int(mode)), QString::fromLatin1(art), name, m_canvas->eraserMode() == mode,
                          [this, mode] { m_canvas->setEraserMode(mode); }));
    addGroup(items, modes);
    addGroup(items, widthDots());

    const EraserTargets on = m_canvas->eraserTargets();
    QStringList names;
    QString missing;
    for (const auto& [erases, name] : {std::pair{on.ink, tr("Escritura")}, std::pair{on.highlighter, tr("Resaltado")},
                                       std::pair{on.shapes, tr("Figuras")}, std::pair{on.images, tr("Imágenes")}}) {
        if (erases)
            names << (names.isEmpty() ? name : name.toLower());
        else
            missing = name.toLower();
    }
    const QString what = names.size() == 4 ? tr("Qué borra") : names.size() == 3 ? tr("Todo menos %1").arg(missing) : names.join(tr(" y "));
    Item more = icon(QStringLiteral("erases"), QStringLiteral("sliders"), tr("Qué borra"), false, {}, QStringLiteral("editor"));
    if (roomy) {
        const qreal width = std::ceil(QFontMetricsF(editorFont(14.0, QFont::Medium)).horizontalAdvance(what));
        more.length = width + 46.0;
        more.paint = [this, what](QPainter& p, const QRectF& r, bool) {
            p.setFont(editorFont(14.0, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(r.adjusted(14.0, 0.0, -26.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, what);
            paintMenuChevron(p, QPointF(r.right() - 19.0, r.center().y()), 13.0, m_pal.text2);
        };
    }
    more.tap = [this](const QRect& anchor) { emit eraserPanelRequested(anchor); };
    addGroup(items, {more});
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::fillItems(bool roomy) {
    Items items;
    addGroup(items, shades(m_canvas->shadePattern(), [this](ShadePattern pattern) { m_canvas->setShadePattern(pattern); }));
    addGroup(items, {slider(QStringLiteral("opacity"), tr("Intensidad"), roomy, shadeToSlider(m_canvas->shadeOpacity(), m_canvas->shadePattern()),
                            [this](double v, bool finished) {
        m_canvas->setShadeOpacity(sliderToShade(v, m_canvas->shadePattern()), !finished);
    })});
    addGroup(items, toolColors());
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::shapeItems(bool roomy) {
    const SelectionStyle style = m_canvas->hasSelection() ? m_canvas->selectionStyle() : SelectionStyle{};
    const int now = EditorShapesPanel::figureOf(m_canvas);
    Items items, figures;
    QVector<int> quick = m_shapes->quickFiguresWith(now);
    if (!roomy && vertical() && height() < 700)
        quick = {now >= 0 ? now : quick.first()};
    for (const int figure : std::as_const(quick))
        figures.append(icon(QStringLiteral("figure%1").arg(figure), EditorShapesPanel::figureIcon(figure), EditorShapesPanel::figureName(figure),
                            figure == now, [this, figure] {
            emit popoversShouldClose();
            m_shapes->useFigure(figure);
        }, QStringLiteral("editor")));
    figures.append(icon(QStringLiteral("figures"), QStringLiteral("grid"), tr("Todas las figuras"), false, [this] { emit figuresRequested(); }));
    addGroup(items, figures);
    if (m_canvas->hasSelection())
        addGroup(items, endings(style));

    Items line = widthDots([this](double w, bool finished) {
        if (m_canvas->hasSelection()) {
            SelectionStyle s;
            s.width = w;
            setSelection(s, !finished);
        }
    });
    const LinePattern pattern = style.pattern.value_or(m_canvas->linePattern());
    if (pattern != LinePattern::Dimension && !m_canvas->selectedShapeIsDimension()) // la cota siempre es continua
        line += patterns(pattern);
    addGroup(items, line);
    addGroup(items, toolColors());
    if (m_canvas->hasSelection())
        addGroup(items, {trash()});
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::laserItems() {
    Items items, modes;
    for (const auto& [mode, name] : {std::pair{LaserMode::Trail, tr("Raya")}, std::pair{LaserMode::Dot, tr("Punto")}})
        modes.append(glyph(QStringLiteral("laser%1").arg(int(mode)), name, m_canvas->laserMode() == mode,
                           [this, mode] { m_canvas->setLaserMode(mode); }, [mode](QPainter& p, const QRectF& r, const QColor& color) {
            if (mode == LaserMode::Dot) {
                p.setPen(Qt::NoPen);
                p.setBrush(color);
                p.drawEllipse(r.center(), 4.5, 4.5);
                return;
            }
            QPainterPath wave(r.center() + QPointF(-9.0, 3.5));
            wave.cubicTo(r.center() + QPointF(-4.0, -9.0), r.center() + QPointF(3.0, 10.0), r.center() + QPointF(9.0, -3.5));
            p.setPen(QPen(color, 2.0, Qt::SolidLine, Qt::RoundCap));
            p.drawPath(wave);
        }));
    addGroup(items, modes);
    addGroup(items, widthDots());
    if (m_canvas->laserMode() == LaserMode::Trail) {
        const auto step = [this](int by) {
            Item it = icon(by < 0 ? QStringLiteral("less") : QStringLiteral("more"), by < 0 ? QStringLiteral("minus") : QStringLiteral("plus"),
                           by < 0 ? tr("Que dure menos") : tr("Que dure más"), false,
                           [this, by] { m_canvas->setLaserDurationMs(m_canvas->laserDurationMs() + by * 1000); });
            it.repeats = true;
            return it;
        };
        addGroup(items, {step(-1), label(QStringLiteral("%1 s").arg(m_canvas->laserDurationMs() / 1000), 40.0, true), step(1)});
    }
    addGroup(items, toolColors());
    return items;
}

EditorOptionsBar::Items EditorOptionsBar::pointItems(bool) {
    Items items;
    addGroup(items, {chip(QStringLiteral("point"), QStringLiteral("sel"), tr("Tocar"), m_tool == ToolType::Select,
                          [this] { m_canvas->setTool(ToolType::Select); }),
                     chip(QStringLiteral("lasso"), QStringLiteral("lasso"), tr("Lazo"), m_tool == ToolType::Lasso,
                          [this] { m_canvas->setTool(ToolType::Lasso); }),
                     chip(QStringLiteral("hand"), QStringLiteral("hand"), tr("Mover"), m_tool == ToolType::Hand,
                          [this] { m_canvas->setTool(ToolType::Hand); })});
    if (m_tool == ToolType::Lasso) { // qué coge el lazo: siempre queda al menos una cosa
        const LassoTargetFilter now = m_canvas->lassoTargetFilter();
        Items targets;
        for (const auto& [part, art, name] : {std::tuple{&LassoTargetFilter::ink, "pen", tr("Escritura")},
                                              std::tuple{&LassoTargetFilter::highlighter, "hl", tr("Resaltado")},
                                              std::tuple{&LassoTargetFilter::shapes, "shapes", tr("Figuras")},
                                              std::tuple{&LassoTargetFilter::images, "img", tr("Imágenes")}})
            targets.append(icon(QStringLiteral("target-") + QLatin1String(art), QString::fromLatin1(art), name, now.*part, [this, part = part] {
                LassoTargetFilter next = m_canvas->lassoTargetFilter();
                next.*part = !(next.*part);
                if (next.ink || next.highlighter || next.shapes || next.images)
                    m_canvas->setLassoTargetFilter(next);
            }));
        addGroup(items, targets);
    }
    return items;
}

void EditorOptionsBar::pickTextSize(double size) {
    const InlineTextState now = m_canvas->inlineTextState();
    m_canvas->setInlineTextStyle(now.fontFamilyIndex, std::clamp(size, now.isLatex ? 6.0 : 2.0, 200.0), now.bold, now.italic);
}

EditorOptionsBar::Items EditorOptionsBar::textItems(bool roomy, bool formula) {
    const InlineTextState now = m_canvas->inlineTextState();
    Items items;
    if (!formula) {
        const BundledFontInfo& font = bundledFontAt(now.fontFamilyIndex);
        const QString name = roomy ? QString::fromUtf8(font.displayName) : QStringLiteral("Aa");
        const QFont look = makeCatalogFont(now.fontFamilyIndex, 16.0 * font.previewScale);
        Item letter = icon(QStringLiteral("font"), {}, tr("Letra"), false, {});
        letter.length = roomy ? std::clamp(std::ceil(QFontMetricsF(look).horizontalAdvance(name)) + 46.0, 76.0, 190.0) : 42.0;
        letter.paint = [this, name, look, roomy](QPainter& p, const QRectF& r, bool) {
            p.setFont(look);
            p.setPen(m_pal.text);
            if (!roomy) {
                p.drawText(r, Qt::AlignCenter, name);
                return;
            }
            const QRectF at = r.adjusted(14.0, 0.0, -28.0, 0.0);
            p.drawText(at, Qt::AlignLeft | Qt::AlignVCenter, QFontMetricsF(look).elidedText(name, Qt::ElideRight, at.width()));
            paintMenuChevron(p, QPointF(r.right() - 18.0, r.center().y()), 13.0, m_pal.text2);
        };
        letter.tap = [this](const QRect& anchor) { emit fontsRequested(anchor); };
        addGroup(items, {letter});
    }
    const auto step = [this, formula](int sign) {
        Item it = icon(sign < 0 ? QStringLiteral("smaller") : QStringLiteral("bigger"), sign < 0 ? QStringLiteral("minus") : QStringLiteral("plus"),
                       sign < 0 ? tr("Más pequeña") : tr("Más grande"), false,
                       [this, formula, sign] {
                           const double cur = m_canvas->inlineTextState().fontSize;
                           double by = 2.0;
                           if (formula) {
                               by = (cur < 12.0 || (sign < 0 && cur <= 12.0)) ? 1.0 : 3.0;
                           } else if (cur < 6.0 || (sign < 0 && cur <= 6.0)) {
                               by = 0.5;
                           } else if (cur < 12.0 || (sign < 0 && cur <= 12.0)) {
                               by = 1.0;
                           }
                           pickTextSize(cur + sign * by);
                       });
        it.repeats = true;
        return it;
    };
    const QString sizeLabel = (now.fontSize < 10.0 && std::abs(now.fontSize - std::round(now.fontSize)) > 0.05)
        ? QString::number(now.fontSize, 'f', 1)
        : QString::number(qRound(now.fontSize));
    addGroup(items, {step(-1), typed(m_size, 44.0, sizeLabel), step(1)});
    if (!formula) {
        addGroup(items, {icon(QStringLiteral("bold"), QStringLiteral("bold"), tr("Negrita"), now.bold, [this] {
                             const InlineTextState t = m_canvas->inlineTextState();
                             m_canvas->setInlineTextStyle(t.fontFamilyIndex, t.fontSize, !t.bold, t.italic);
                         }, QStringLiteral("editor")),
                         icon(QStringLiteral("italic"), QStringLiteral("italic"), tr("Cursiva"), now.italic, [this] {
                             const InlineTextState t = m_canvas->inlineTextState();
                             m_canvas->setInlineTextStyle(t.fontFamilyIndex, t.fontSize, t.bold, !t.italic);
                         }, QStringLiteral("editor"))});
    }
    addGroup(items, selectionColors(m_canvas->selectionStyle().color.value_or(m_canvas->textColor())));
    return items;
}

} // namespace finily
