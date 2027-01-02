#include "ui/editor/EditorColorPopover.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorPenDrawing.h"
#include "ui/home/HomeTheme.h"

#include "core/Utils.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <utility>

namespace finily {

namespace {
constexpr qreal kW = 330.0;
constexpr qreal kPad = 8.0;
constexpr qreal kInner = kW - 2.0 * kPad;
constexpr qreal kTonesY = 54.0, kToneH = 37.0;
constexpr qreal kRowsY = 52.0, kRowH = 46.0;
constexpr qreal kKnob = 13.0;
constexpr int kDropper = 40; // el botón del gotero

// 8 matices × (pastel, claro, medio, oscuro) + fila de grises.
const char* const kTones[5][8] = {
    {"#FECACA", "#FED7AA", "#FEF08A", "#BBF7D0", "#99F6E4", "#BFDBFE", "#DDD6FE", "#FBCFE8"},
    {"#F87171", "#FB923C", "#FACC15", "#4ADE80", "#2DD4BF", "#60A5FA", "#A78BFA", "#F472B6"},
    {"#DC2626", "#EA580C", "#CA8A04", "#16A34A", "#0D9488", "#2563EB", "#7C3AED", "#DB2777"},
    {"#7F1D1D", "#7C2D12", "#713F12", "#14532D", "#134E4A", "#1E3A8A", "#4C1D95", "#831843"},
    {"#FFFFFF", "#E5E7EB", "#9CA3AF", "#6B7280", "#4B5563", "#374151", "#1F2937", "#000000"},
};

struct PresetPalette { const char* name; StorePalette::Use use; const char* colors[5]; };
// Cada una se lee bien en su papel. El mostaza y los pasteles no entran en las de papel claro.
const PresetPalette kPresets[] = {
    {"Papel claro", StorePalette::LightPaper, {"#18181B", "#2563EB", "#DC2626", "#16A34A", "#7C3AED"}},
    {"Papel crema", StorePalette::LightPaper, {"#292524", "#B91C1C", "#1D4ED8", "#0F766E", "#B45309"}},
    {"Vivos", StorePalette::LightPaper, {"#111827", "#2563EB", "#E11D48", "#15803D", "#C2410C"}},
    {"Océano", StorePalette::LightPaper, {"#0C4A6E", "#0369A1", "#0E7490", "#0F766E", "#4338CA"}},
    {"Bosque", StorePalette::LightPaper, {"#1C3D2E", "#15803D", "#4D7C0F", "#92400E", "#A16207"}},
    {"Atardecer", StorePalette::LightPaper, {"#7C2D12", "#DC2626", "#C2410C", "#BE185D", "#7E22CE"}},
    {"Frutos rojos", StorePalette::LightPaper, {"#4A044E", "#9D174D", "#E11D48", "#7C3AED", "#1D4ED8"}},
    {"Tierra", StorePalette::LightPaper, {"#3F2A1D", "#8B4513", "#A0522D", "#6B705C", "#9A6B15"}},
    {"Pizarra", StorePalette::DarkPaper, {"#FFFFFF", "#FACC15", "#4ADE80", "#60A5FA", "#F472B6"}},
    {"Pizarra verde", StorePalette::DarkPaper, {"#F8FAF5", "#FDE68A", "#FDBA74", "#A5F3FC", "#FBCFE8"}},
    {"Azul noche", StorePalette::DarkPaper, {"#FFFFFF", "#FDE047", "#7DD3FC", "#86EFAC", "#FDA4AF"}},
    {"Tizas", StorePalette::DarkPaper, {"#F5F5F4", "#FCD5CE", "#FFF3B0", "#CDEAC0", "#BFD7FF"}},
    {"Neón", StorePalette::DarkPaper, {"#FFFFFF", "#39FF88", "#22D3EE", "#FF6AD5", "#FFE600"}},
    {"Aurora", StorePalette::DarkPaper, {"#E9D5FF", "#5EEAD4", "#86EFAC", "#93C5FD", "#F0ABFC"}},
    {"Pastel", StorePalette::DarkPaper, {"#F87171", "#FB923C", "#2DD4BF", "#60A5FA", "#A78BFA"}},
    {"Clásicos", StorePalette::Highlighter, {"#FACC15", "#86EFAC", "#93C5FD", "#F9A8D4", "#FDBA74"}},
    {"Flúor", StorePalette::Highlighter, {"#FDFF32", "#39FF14", "#00E5FF", "#FF3EA5", "#FF9F1C"}},
    {"Suaves", StorePalette::Highlighter, {"#FDE68A", "#BBF7D0", "#BAE6FD", "#FBCFE8", "#DDD6FE"}},
    {"Menta y lavanda", StorePalette::Highlighter, {"#99F6E4", "#A7F3D0", "#C4B5FD", "#DDD6FE", "#BAE6FD"}},
    {"Durazno", StorePalette::Highlighter, {"#FED7AA", "#FECACA", "#FDE68A", "#FBCFE8", "#FDBA74"}},
};
const QString kUserPaletteKey = QStringLiteral("palettes/custom"), kRemovedKey = QStringLiteral("palettes/removed");
constexpr int kRowsShown = 8; // las demás, deslizando

bool sameColor(const QColor& a, const QColor& b) {
    return a.isValid() && b.isValid() && a.rgb() == b.rgb();
}
} // namespace

// Las paletas, una por fila. Quitar: la × al pasar por encima o el botón derecho.
class EditorPaletteList final : public EditorScrollView {
public:
    using EditorScrollView::EditorScrollView;

    std::function<void(int)> onChosen;
    std::function<void(int)> onRemoved;
    std::function<void()> onSave;

    void setRows(const QVector<EditorColorPopover::Palette>& rows, const QVector<QColor>& bar) {
        m_rows = rows;
        m_bar = bar;
        m_current = -1;
        for (int i = 0; i < rows.size() && m_current < 0; ++i)
            if (rows.at(i).colors.size() == bar.size()
                && std::equal(bar.cbegin(), bar.cend(), rows.at(i).colors.cbegin(), sameColor))
                m_current = i;
        setContentHeight(rowCount() * kRowH);
        update();
    }
    int rowCount() const { return int(m_rows.size()) + first(); }
    void showCurrent() { scrollTo(std::max(0, m_current - 2) * kRowH, false); }

protected:
    // El código par es la fila; el impar, su ×.
    int itemAt(const QPointF& pos) const override {
        const int row = int(std::floor(pos.y() / kRowH));
        if (row < 0 || row >= rowCount() || pos.x() < 0.0 || pos.x() > width())
            return -1;
        return row * 2 + (row >= first() && removeRect(row).contains(pos));
    }
    void itemTapped(int code) override {
        const int row = code / 2 - first();
        if (row < 0)
            onSave();
        else if (code % 2)
            onRemoved(row);
        else
            onChosen(row);
    }
    void itemMenu(int code) override {
        if (code / 2 >= first())
            onRemoved(code / 2 - first());
    }
    void paintContent(QPainter& p, const QRectF& visible) override {
        for (int i = -first(); i < m_rows.size(); ++i) {
            const int row = i + first();
            const QRectF r(0.0, row * kRowH, width(), kRowH);
            if (!r.intersects(visible))
                continue;
            const bool current = i >= 0 && i == m_current, hovered = m_hover >= 0 && m_hover / 2 == row;
            if (hovered || current) {
                p.setPen(Qt::NoPen);
                p.setBrush(current ? m_pal.fill2 : m_pal.hover);
                p.drawRoundedRect(r, 14.0, 14.0);
            }
            p.setFont(editorFont(14.0, current ? QFont::DemiBold : QFont::Medium));
            p.setPen(m_pal.text);
            if (i < 0) {
                paintUiIcon(&p, QRectF(r.left() + 14.0, r.center().y() - 11.0, 22.0, 22.0), QStringLiteral("plus"), m_pal.text);
                p.drawText(r.adjusted(50.0, 0.0, 0.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, tr("Guardar mis colores de ahora"));
                continue;
            }
            p.drawText(r.adjusted(14.0, 0.0, 0.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, m_rows.at(i).name);
            if (hovered) {
                const QPointF c = removeRect(row).center();
                paintUiIcon(&p, QRectF(c - QPointF(8.0, 8.0), QSizeF(16.0, 16.0)), QStringLiteral("x"), m_hover % 2 ? m_pal.text : m_pal.text2);
            }
            const QVector<QColor>& colors = m_rows.at(i).colors;
            for (int k = 0; k < colors.size(); ++k) {
                const QPointF c(r.right() - 26.0 - (colors.size() - 1 - k) * 19.0, r.center().y());
                p.setPen(QPen(m_pal.panel, 2.0));
                p.setBrush(colors.at(k));
                p.drawEllipse(c, 12.0, 12.0);
                p.setPen(QPen(m_pal.border, 1.0)); // que el blanco no se pierda en el panel
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(c, 11.0, 11.0);
            }
        }
    }

private:
    // La primera fila es «Guardar», salvo que los colores de ahora ya sean una de la lista.
    int first() const { return m_current < 0 && m_bar.size() == 5; }
    QRectF removeRect(int row) const { return QRectF(150.0, row * kRowH, 40.0, kRowH); }

    QVector<EditorColorPopover::Palette> m_rows;
    QVector<QColor> m_bar;
    int m_current = -1;
};

EditorColorPopover::EditorColorPopover(QWidget* parent)
    : EditorGlassCard(parent) {
    setMouseTracking(true);
    hide();

    m_seg = new EditorSegControl(this);
    m_seg->setFixedHeight(36);
    m_seg->setGeometry(int(kPad), int(kPad), int(kInner), 36);
    connect(m_seg, &EditorSegControl::currentIndexChanged, this, [this](int i) {
        setTab(Tab(i));
    });
    // Para pegar un color exacto (#RRGGBB).
    m_hexEdit = new EditorLineEdit(this);
    m_hexEdit->setMaxLength(7);
    m_hexEdit->setGeometry(int(kPad), 178, int(kInner) - kDropper - 6, 40);
    m_hexEdit->setText(m_color.name(QColor::HexRgb).toUpper());
    connect(m_hexEdit, &QLineEdit::editingFinished, this, [this] {
        const QString text = m_hexEdit->text().trimmed();
        const QColor c(text.startsWith(QLatin1Char('#')) ? text : QLatin1Char('#') + text);
        if (c.isValid() && !sameColor(c, m_color))
            pickColor(c, true);
        m_hexEdit->setText(m_color.name(QColor::HexRgb).toUpper());
    });
    connect(m_hexEdit, &QLineEdit::returnPressed, this, &EditorColorPopover::finished);
    m_dropper = new EditorIconButton(QStringLiteral("dropper"), QStringLiteral("ui"), this);
    m_dropper->setGeometry(int(kPad + kInner) - kDropper, 178, kDropper, kDropper);
    m_dropper->setIconSizePx(20.0);
    m_dropper->setToolTip(QStringLiteral("Copiar un color de la hoja"));
    connect(m_dropper, &EditorIconButton::clicked, this, &EditorColorPopover::dropperRequested);
    m_list = new EditorPaletteList(this);
    m_list->onChosen = [this](int row) {
        m_barColors = m_palettes.at(row).colors;
        emit paletteChosen(m_barColors);
        emit finished();
    };
    m_list->onRemoved = [this](int row) { removePalette(row); };
    m_list->onSave = [this] {
        QStringList saved = readAppSetting(kUserPaletteKey).toStringList();
        for (const QColor& c : std::as_const(m_barColors))
            saved << c.name(QColor::HexRgb);
        writeAppSetting(kUserPaletteKey, saved);
        loadPalettes();
        setTab(Tab::Palettes);
    };
    setPaletteMode(false);
}

void EditorColorPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_seg->applyEditorTheme(dark);
    m_dropper->applyEditorTheme(dark);
    m_list->applyEditorTheme(dark);
    m_hexEdit->setStyleSheet(QStringLiteral("QLineEdit { background: %1; color: %2; border: none; border-radius: 12px;"
                                            " padding: 0 14px; selection-background-color: rgba(10,132,255,0.24); selection-color: %2; }")
                                 .arg(m_pal.fill1.name(QColor::HexArgb), m_pal.text.name()));
    m_hexEdit->setFont(editorFont(14.0, QFont::Medium));
}

void EditorColorPopover::setColor(const QColor& color) {
    // Con el mismo color se conservan tono y viveza: un gris o un negro no los borra al arrastrar.
    if (!color.isValid() || sameColor(color, m_color))
        return;
    m_color = color;
    float h = 0.0f, s = 0.0f, l = 0.0f;
    m_color.getHslF(&h, &s, &l);
    if (h >= 0.0f)
        m_hsl[0] = double(h);
    m_hsl[1] = double(s);
    m_hsl[2] = double(l);
    m_hexEdit->setText(m_color.name(QColor::HexRgb).toUpper());
    update();
}

void EditorColorPopover::setPaletteMode(bool on, const QVector<QColor>& barColors, StorePalette::Use use) {
    m_barColors = barColors.mid(0, 5);
    m_use = use;
    loadPalettes();
    m_paletteMode = on;
    m_seg->setOptions(on ? QStringList{QStringLiteral("Colores"), QStringLiteral("A tu gusto"), QStringLiteral("Paletas")}
                         : QStringList{QStringLiteral("Colores"), QStringLiteral("A tu gusto")});
    setTab(!on && m_tab == Tab::Palettes ? Tab::Tones : m_tab);
    m_list->showCurrent();
}

void EditorColorPopover::setDropperVisible(bool on) {
    m_canCopy = on;
    m_hexEdit->setFixedWidth(m_seg->width() - (on ? kDropper + 6 : 0));
    m_dropper->setVisible(on && m_tab == Tab::Custom);
}

void EditorColorPopover::setBarColors(const QVector<QColor>& colors) {
    if (!m_paletteMode || m_barColors == colors.mid(0, 5))
        return;
    m_barColors = colors.mid(0, 5);
    setTab(m_tab);
}

void EditorColorPopover::setTab(Tab tab) {
    m_tab = tab;
    m_hover = -1;
    m_seg->setCurrentIndex(int(tab));
    m_hexEdit->setVisible(tab == Tab::Custom);
    m_dropper->setVisible(tab == Tab::Custom && m_canCopy);
    m_list->setVisible(tab == Tab::Palettes);
    qreal h = 226.0;
    if (tab == Tab::Tones)
        h = kTonesY + 5.0 * kToneH + kPad;
    else if (tab == Tab::Palettes) {
        m_list->setRows(m_palettes, m_barColors);
        m_list->setGeometry(int(kPad), int(kRowsY), int(kInner), int(std::min(m_list->rowCount(), kRowsShown) * kRowH));
        h = kRowsY + m_list->height() + kPad;
    }
    const QSize next(int(kW), int(std::round(h)));
    if (size() != next) {
        setFixedSize(next);
        emit panelResized();
    }
    update();
}

QRectF EditorColorPopover::toneRect(int row, int col) const {
    const qreal w = (width() - 2 * kPad) / 8.0;
    const qreal h = (height() - kTonesY - kPad) / 5.0;
    return QRectF(kPad + col * w, kTonesY + row * h, w, h);
}

// Primero las del papel que se está usando. El resaltador tiene las suyas.
void EditorColorPopover::loadPalettes() {
    m_palettes.clear();
    const QStringList removed = readAppSetting(kRemovedKey).toStringList(), own = readAppSetting(kUserPaletteKey).toStringList();
    QVector<StorePalette> all;
    for (const PresetPalette& preset : kPresets)
        all.append({QString::fromUtf8(preset.name), QVector<QColor>(std::begin(preset.colors), std::end(preset.colors)), preset.use});
    all += storePalettes();
    const auto add = [&](StorePalette::Use use) {
        for (const StorePalette& palette : std::as_const(all))
            if (palette.use == use && !removed.contains(palette.name))
                m_palettes.append({palette.name, palette.colors, -1});
    };
    for (int i = 0; i + 5 <= own.size(); i += 5)
        m_palettes.append({tr("Mi paleta") + (i ? QStringLiteral(" %1").arg(i / 5 + 1) : QString()),
                           QVector<QColor>(own.cbegin() + i, own.cbegin() + i + 5), i});
    add(m_use);
    if (m_use != StorePalette::Highlighter)
        add(m_use == StorePalette::DarkPaper ? StorePalette::LightPaper : StorePalette::DarkPaper);
}

// Se quita de la lista; los colores de la barra no cambian.
void EditorColorPopover::removePalette(int index) {
    const Palette palette = m_palettes.at(index);
    const QString key = palette.saved >= 0 ? kUserPaletteKey : kRemovedKey;
    const QStringList before = readAppSetting(key).toStringList();
    writeAppSetting(key, palette.saved >= 0 ? before.mid(0, palette.saved) + before.mid(palette.saved + 5) : before + QStringList{palette.name});
    const auto refresh = [this] {
        loadPalettes();
        setTab(m_tab);
    };
    refresh();
    emit paletteRemoved(palette.name, [key, before, refresh] {
        writeAppSetting(key, before);
        refresh();
    });
}

QRectF EditorColorPopover::barRect(int i) const {
    return QRectF(120.0, 70.0 + i * 36.0, 192.0, 12.0);
}

int EditorColorPopover::hitAt(const QPointF& pos) const {
    if (m_tab == Tab::Tones) {
        const QRectF grid = toneRect(0, 0).united(toneRect(4, 7));
        if (!grid.contains(pos))
            return -1;
        return std::min(4, int((pos.y() - grid.top()) / toneRect(0, 0).height())) * 8 + std::min(7, int((pos.x() - grid.left()) / toneRect(0, 0).width()));
    }
    if (m_tab == Tab::Palettes)
        return -1;
    for (int i = 0; i < 3; ++i)
        if (barRect(i).adjusted(-8.0, -12.0, 8.0, 12.0).contains(pos))
            return i;
    return -1;
}

void EditorColorPopover::pickColor(const QColor& c, bool commit) {
    setColor(c);
    update();
    if (commit)
        m_live.finish([this] { emit colorPicked(m_color, false); });
    else
        m_live.drag([this] { emit colorPicked(m_color, true); });
}

void EditorColorPopover::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (m_tab == Tab::Tones) {
        QPainterPath clip;
        clip.addRoundedRect(toneRect(0, 0).united(toneRect(4, 7)), 14.0, 14.0);
        p.save();
        p.setClipPath(clip);
        int sel = -1;
        for (int i = 0; i < 40; ++i) {
            const QColor c(kTones[i / 8][i % 8]);
            // Medio punto de más: sin rendijas entre casillas.
            p.fillRect(toneRect(i / 8, i % 8).adjusted(0.0, 0.0, 0.6, 0.6), c);
            if (sameColor(c, m_color))
                sel = i;
        }
        p.restore();
        if (m_hover >= 0 && m_hover != sel) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(255, 255, 255, 200), 2.0));
            p.drawRoundedRect(toneRect(m_hover / 8, m_hover % 8).adjusted(2.0, 2.0, -2.0, -2.0), 6.0, 6.0);
        }
        if (sel >= 0) { // la elegida sobresale, con borde blanco
            const QRectF r = toneRect(sel / 8, sel % 8).adjusted(-3.0, -3.0, 3.0, 3.0);
            const QColor selected(kTones[sel / 8][sel % 8]);
            p.setBrush(selected);
            p.setPen(QPen(selected.lightness() > 205 ? QColor("#24242A") : QColor(Qt::white), 2.5));
            p.drawRoundedRect(r, 9.0, 9.0);
        }
        return;
    }

    if (m_tab == Tab::Palettes)
        return; // las pinta su lista

    // A tu gusto: muestra grande y tres deslizadores.
    p.setPen(QPen(m_pal.border, 1.0));
    p.setBrush(m_color);
    p.drawEllipse(QPointF(60.0, 112.0), 42.0, 42.0);
    const QColor vivid = QColor::fromHslF(float(m_hsl[0]), 1.0f, 0.5f);
    for (int i = 0; i < 3; ++i) {
        const QRectF b = barRect(i);
        QLinearGradient g(b.topLeft(), b.topRight());
        if (i == 0) {
            for (int k = 0; k <= 6; ++k)
                g.setColorAt(k / 6.0, QColor::fromHslF(float(k % 6) / 6.0f, 1.0f, 0.5f));
        } else if (i == 1) {
            g.setColorAt(0.0, QColor("#888888"));
            g.setColorAt(1.0, vivid);
        } else {
            g.setColorAt(0.0, Qt::black);
            g.setColorAt(0.5, vivid);
            g.setColorAt(1.0, Qt::white);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        p.drawRoundedRect(b, 6.0, 6.0);
        paintEditorKnob(p, QPointF(b.left() + kKnob + m_hsl[size_t(i)] * (b.width() - 2.0 * kKnob), b.center().y()), kKnob);
    }
}

void EditorColorPopover::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    event->accept();
    const int hit = hitAt(event->position());
    if (hit < 0)
        return;
    if (m_tab == Tab::Tones) {
        pickColor(QColor(kTones[hit / 8][hit % 8]), true);
        m_choosing = true;
    } else if (m_tab == Tab::Custom) {
        m_dragBar = hit;
        dragBar(event->position().x());
    }
}

void EditorColorPopover::dragBar(qreal x) {
    const QRectF b = barRect(m_dragBar);
    const qreal v = std::clamp((x - b.left() - kKnob) / (b.width() - 2.0 * kKnob), 0.0, 1.0);
    const auto keep = [&] {
        m_hsl[size_t(m_dragBar)] = m_dragBar == 0 ? std::min(v, 0.999) : v;
        return m_hsl;
    }();
    pickColor(QColor::fromHslF(float(keep[0]), float(keep[1]), float(keep[2])), false);
    m_hsl = keep; // el redondeo a 8 bits no mueve las otras bolas
    update();
}

void EditorColorPopover::mouseMoveEvent(QMouseEvent* event) {
    if (m_dragBar >= 0) {
        dragBar(event->position().x());
        return;
    }
    const int h = hitAt(event->position());
    if (h != m_hover) {
        m_hover = h;
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorColorPopover::leaveEvent(QEvent* event) {
    m_hover = -1;
    update();
    EditorGlassCard::leaveEvent(event);
}

void EditorColorPopover::mouseReleaseEvent(QMouseEvent*) {
    if (m_dragBar >= 0) {
        m_dragBar = -1;
        m_live.finish([this] { emit colorPicked(m_color, false); });
    }
    if (std::exchange(m_choosing, false)) // al soltar: el resto del toque no cae en la hoja
        emit finished();
}

// ---------------- EditorSliderPopover ----------------

namespace {
constexpr qreal kTrackLeft = 22.0, kSliderKnob = 11.0;
}

EditorSliderPopover::EditorSliderPopover(QWidget* parent)
    : EditorGlassCard(parent) {
    setFixedSize(300, 60);
    setCursor(Qt::PointingHandCursor);
    hide();
}

void EditorSliderPopover::configure(const EditorSliderSpec& spec) {
    m_spec = spec;
    m_dragging = false;
    update();
}

void EditorSliderPopover::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF track(kTrackLeft, height() * 0.5 - 8.0, width() - 2.0 * kTrackLeft, 16.0);
    if (m_spec.steps > 1) {
        paintWidthSteps(p, track, 1 + int(std::lround(m_spec.value * (m_spec.steps - 1))), m_spec.factory, 13.0, m_pal.text2, m_pal.fill2);
        return;
    }
    QLinearGradient fade(track.topLeft(), track.topRight());
    fade.setColorAt(0.0, m_pal.fill1);
    fade.setColorAt(1.0, m_pal.text2);
    p.setPen(Qt::NoPen);
    p.setBrush(fade);
    p.drawRoundedRect(track.adjusted(0.0, 3.0, 0.0, -3.0), 5.0, 5.0);
    paintEditorKnob(p, QPointF(track.left() + m_spec.value * track.width(), track.center().y()), kSliderKnob);
}

void EditorSliderPopover::dragTo(qreal x, bool finished) {
    m_spec.value = std::clamp((x - kTrackLeft) / (width() - 2.0 * kTrackLeft), 0.0, 1.0);
    if (m_spec.steps > 1)
        m_spec.value = std::round(m_spec.value * (m_spec.steps - 1)) / (m_spec.steps - 1);
    update();
    if (finished)
        m_live.finish([set = m_spec.set, value = m_spec.value] { set(value, true); });
    else
        m_live.drag([set = m_spec.set, value = m_spec.value] { set(value, false); });
}

void EditorSliderPopover::mousePressEvent(QMouseEvent* event) {
    event->accept();
    if (event->button() != Qt::LeftButton)
        return;
    m_dragging = true;
    dragTo(event->position().x(), false);
}

void EditorSliderPopover::mouseMoveEvent(QMouseEvent* event) {
    if (m_dragging)
        dragTo(event->position().x(), false);
}

void EditorSliderPopover::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && std::exchange(m_dragging, false))
        dragTo(event->position().x(), true);
}

} // namespace finily
