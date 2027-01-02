#include "ui/editor/EditorColorPopover.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorPenDrawing.h"
#include "ui/home/HomeTheme.h"

#include "core/Utils.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>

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

struct PresetPalette { const char* name; const char* colors[5]; };
const PresetPalette kPresets[] = {
    {"Papel claro", {"#18181B", "#2563EB", "#DC2626", "#16A34A", "#7C3AED"}},
    {"Pizarra", {"#FFFFFF", "#FACC15", "#4ADE80", "#60A5FA", "#F472B6"}},
    {"Pastel", {"#F87171", "#FB923C", "#2DD4BF", "#60A5FA", "#A78BFA"}},
    {"Marcadores", {"#FACC15", "#4ADE80", "#60A5FA", "#F472B6", "#FB923C"}},
    {"Crema", {"#292524", "#DC2626", "#2563EB", "#0D9488", "#D97706"}},
};
const QString kUserPaletteKey = QStringLiteral("palettes/custom"), kRemovedKey = QStringLiteral("palettes/removed");

bool sameColor(const QColor& a, const QColor& b) {
    return a.isValid() && b.isValid() && a.rgb() == b.rgb();
}
} // namespace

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
    m_hold = new QTimer(this);
    m_hold->setSingleShot(true);
    m_hold->setInterval(600);
    connect(m_hold, &QTimer::timeout, this, [this] {
        if (m_tab == Tab::Palettes && m_hover >= 0 && m_hover < paletteCount())
            removePalette(m_hover);
    });
    setPaletteMode(false);
}

void EditorColorPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_seg->applyEditorTheme(dark);
    m_dropper->applyEditorTheme(dark);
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

void EditorColorPopover::setPaletteMode(bool on, const QVector<QColor>& barColors) {
    m_barColors = barColors.mid(0, 5);
    loadPalettes();
    m_paletteMode = on;
    m_seg->setOptions(on ? QStringList{QStringLiteral("Colores"), QStringLiteral("A tu gusto"), QStringLiteral("Paletas")}
                         : QStringList{QStringLiteral("Colores"), QStringLiteral("A tu gusto")});
    setTab(!on && m_tab == Tab::Palettes ? Tab::Tones : m_tab);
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
    update();
}

void EditorColorPopover::setTab(Tab tab) {
    m_tab = tab;
    m_hover = -1;
    m_seg->setCurrentIndex(int(tab));
    m_hexEdit->setVisible(tab == Tab::Custom);
    m_dropper->setVisible(tab == Tab::Custom && m_canCopy);
    qreal h = 226.0;
    if (tab == Tab::Tones)
        h = kTonesY + 5.0 * kToneH + kPad;
    else if (tab == Tab::Palettes)
        h = kRowsY + (paletteCount() + 1) * kRowH + kPad;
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

QRectF EditorColorPopover::paletteRowRect(int i) const {
    return QRectF(kPad, kRowsY + i * kRowH, kInner, kRowH);
}

QRectF EditorColorPopover::removeRect(int i) const {
    const QRectF r = paletteRowRect(i);
    return QRectF(r.left() + 150.0, r.top(), 40.0, r.height());
}

void EditorColorPopover::loadPalettes() {
    m_palettes.clear();
    const QStringList removed = readAppSetting(kRemovedKey).toStringList(), own = readAppSetting(kUserPaletteKey).toStringList();
    for (const PresetPalette& preset : kPresets) {
        if (removed.contains(QString::fromUtf8(preset.name)))
            continue;
        Palette palette{QString::fromUtf8(preset.name), {}};
        for (const char* c : preset.colors)
            palette.colors.append(QColor(c));
        m_palettes.append(palette);
    }
    if (own.size() == 5)
        m_palettes.append({{}, QVector<QColor>(own.cbegin(), own.cend())});
}

// Se quita de la lista; los colores de la barra no cambian.
void EditorColorPopover::removePalette(int index) {
    const QString name = m_palettes.at(index).name, key = name.isEmpty() ? kUserPaletteKey : kRemovedKey;
    const QStringList before = readAppSetting(key).toStringList();
    writeAppSetting(key, name.isEmpty() ? QStringList{} : before + QStringList{name});
    const auto refresh = [this] {
        loadPalettes();
        setTab(m_tab);
    };
    refresh();
    emit paletteRemoved(name.isEmpty() ? tr("Mi paleta") : name, [key, before, refresh] {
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
    if (m_tab == Tab::Palettes) {
        for (int i = 0; i <= paletteCount(); ++i)
            if (paletteRowRect(i).contains(pos))
                return i;
        return -1;
    }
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

    if (m_tab == Tab::Palettes) {
        const int n = paletteCount();
        for (int i = 0; i <= n; ++i) {
            const QRectF r = paletteRowRect(i);
            const QVector<QColor> cols = i < n ? m_palettes.at(i).colors : QVector<QColor>{};
            const bool current = !cols.isEmpty() && cols.size() == m_barColors.size()
                && std::equal(cols.cbegin(), cols.cend(), m_barColors.cbegin(), sameColor);
            if (i == m_hover || current) {
                p.setPen(Qt::NoPen);
                p.setBrush(current ? m_pal.fill2 : m_pal.hover);
                p.drawRoundedRect(r, 14.0, 14.0);
            }
            p.setFont(editorFont(14.0, current ? QFont::DemiBold : QFont::Medium));
            p.setPen(m_pal.text);
            if (i == n) {
                paintUiIcon(&p, QRectF(r.left() + 14.0, r.center().y() - 11.0, 22.0, 22.0), QStringLiteral("plus"), m_pal.text);
                p.drawText(r.adjusted(50.0, 0.0, 0.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter,
                           QStringLiteral("Guardar mis colores de ahora"));
                continue;
            }
            p.drawText(r.adjusted(14.0, 0.0, 0.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter,
                       m_palettes.at(i).name.isEmpty() ? tr("Mi paleta") : m_palettes.at(i).name);
            if (i == m_hover) {
                const QPointF c = removeRect(i).center();
                paintUiIcon(&p, QRectF(c - QPointF(8.0, 8.0), QSizeF(16.0, 16.0)), QStringLiteral("x"), m_overRemove ? m_pal.text : m_pal.text2);
            }
            for (int k = 0; k < cols.size(); ++k) {
                p.setPen(QPen(m_pal.panel, 2.0));
                p.setBrush(cols.at(k));
                p.drawEllipse(QPointF(r.right() - 26.0 - (cols.size() - 1 - k) * 19.0, r.center().y()), 12.0, 12.0);
            }
        }
        return;
    }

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
    } else if (hit == paletteCount()) {
        if (m_barColors.size() != 5)
            return;
        QStringList names;
        for (const QColor& c : std::as_const(m_barColors))
            names << c.name(QColor::HexRgb);
        writeAppSetting(kUserPaletteKey, names);
        loadPalettes();
        setTab(Tab::Palettes);
    } else {
        m_hover = hit;
        m_hold->start(); // se elige al soltar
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
    const bool remove = m_tab == Tab::Palettes && h >= 0 && h < paletteCount() && removeRect(h).contains(event->position());
    if (h != m_hover || remove != m_overRemove) {
        m_hold->stop();
        m_hover = h;
        m_overRemove = remove;
        setToolTip(remove ? tr("Quitar") : QString());
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorColorPopover::leaveEvent(QEvent* event) {
    m_hover = -1;
    update();
    EditorGlassCard::leaveEvent(event);
}

void EditorColorPopover::mouseReleaseEvent(QMouseEvent* event) {
    const int row = m_tab == Tab::Palettes ? hitAt(event->position()) : -1;
    if (row >= 0 && row < paletteCount() && (m_hold->isActive() || event->button() == Qt::RightButton)) {
        m_hold->stop();
        if (event->button() == Qt::RightButton || removeRect(row).contains(event->position())) {
            removePalette(row);
            return;
        }
        m_barColors = m_palettes.at(row).colors;
        emit paletteChosen(m_barColors);
        m_choosing = true;
    }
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
