#include "ui/editor/EditorColorPopover.h"

#include "core/Utils.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {
constexpr qreal kW = 284.0;
constexpr qreal kPad = 16.0;
constexpr qreal kTabsY = 58.0;
constexpr qreal kContentY = 102.0;
constexpr qreal kContentH = 186.0;

// Rejilla de tonos: 8 matices × (pastel, claro, medio, oscuro) + fila de grises.
const char* const kTones[5][8] = {
    {"#FECACA", "#FED7AA", "#FEF08A", "#BBF7D0", "#99F6E4", "#BFDBFE", "#DDD6FE", "#FBCFE8"},
    {"#F87171", "#FB923C", "#FACC15", "#4ADE80", "#2DD4BF", "#60A5FA", "#A78BFA", "#F472B6"},
    {"#DC2626", "#EA580C", "#CA8A04", "#16A34A", "#0D9488", "#2563EB", "#7C3AED", "#DB2777"},
    {"#991B1B", "#9A3412", "#854D0E", "#166534", "#115E59", "#1E40AF", "#5B21B6", "#9D174D"},
    {"#FFFFFF", "#E5E7EB", "#9CA3AF", "#6B7280", "#4B5563", "#374151", "#1F2937", "#000000"},
};

struct PresetPalette { const char* name; const char* colors[5]; };
const PresetPalette kPresets[4] = {
    {"Para fondo claro", {"#111827", "#2563EB", "#DC2626", "#16A34A", "#7C3AED"}},
    {"Para fondo oscuro", {"#FFFFFF", "#FDE047", "#4ADE80", "#60A5FA", "#F472B6"}},
    {"Pastel", {"#7DD3C8", "#C4A1FF", "#FF9EB5", "#D9F99D", "#FDBA8C"}},
    {"Sobrio", {"#334155", "#64748B", "#9F1239", "#3F6212", "#92400E"}},
};
const QString kUserPaletteKey = QStringLiteral("palettes/custom");

bool sameColor(const QColor& a, const QColor& b) {
    return a.isValid() && b.isValid() && a.rgb() == b.rgb();
}
} // namespace

EditorColorPopover::EditorColorPopover(QWidget* parent)
    : EditorGlassCard(parent) {
    setRole(Role::PopoverSolid);
    setCornerRadius(16.0);
    setMouseTracking(true);
    hide();

    m_hexEdit = new EditorLineEdit(this);
    m_hexEdit->setMaxLength(7);
    m_hexEdit->setAlignment(Qt::AlignCenter);
    auto applyHex = [this] {
        const QColor c(m_hexEdit->text().trimmed());
        if (c.isValid() && c.name(QColor::HexRgb) != m_color.name(QColor::HexRgb))
            pickColor(c, true);
    };
    connect(m_hexEdit, &QLineEdit::returnPressed, this, applyHex);
    connect(m_hexEdit, &QLineEdit::editingFinished, this, applyHex);

    layoutForMode();
    setColor(m_color);
}

void EditorColorPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    if (m_hexEdit)
        m_hexEdit->applyEditorTheme(dark);
}

void EditorColorPopover::setColor(const QColor& color) {
    if (!color.isValid())
        return;
    m_color = color;
    float h = 0.0f, s = 0.0f, v = 0.0f;
    m_color.getHsvF(&h, &s, &v);
    if (h >= 0.0f)
        m_hue = double(h);
    m_sat = double(s);
    m_val = double(v);
    if (m_hexEdit)
        m_hexEdit->setText(m_color.name(QColor::HexRgb).toUpper());
    update();
}

void EditorColorPopover::setPaletteMode(bool on, const QVector<QColor>& barColors, int activeSlot) {
    m_paletteMode = on;
    m_barColors = barColors.mid(0, 5);
    m_activeSlot = std::clamp(activeSlot, 0, std::max(0, int(m_barColors.size()) - 1));
    const QStringList saved = readAppSetting(kUserPaletteKey).toStringList();
    m_userPalette.clear();
    if (saved.size() == 5)
        for (const QString& n : saved)
            m_userPalette.append(QColor(n));
    if (!on && m_tab == Tab::Palettes)
        m_tab = Tab::Tones;
    layoutForMode();
    update();
}

void EditorColorPopover::layoutForMode() {
    setFixedSize(int(kW), int(kContentY + kContentH + kPad));
    if (m_hexEdit)
        m_hexEdit->setGeometry(int(kW - kPad - 82), 14, 82, 30);
}

QVector<EditorColorPopover::Tab> EditorColorPopover::visibleTabs() const {
    if (m_paletteMode)
        return {Tab::Tones, Tab::Palettes, Tab::Custom};
    return {Tab::Tones, Tab::Custom};
}

QRectF EditorColorPopover::tabRect(int i) const {
    const int n = int(visibleTabs().size());
    const qreal w = (kW - 2 * kPad) / n;
    return QRectF(kPad + i * w, kTabsY, w, 32.0);
}

QRectF EditorColorPopover::slotRect(int i) const {
    return QRectF(kPad + i * 34.0, 15.0, 28.0, 28.0);
}

QRectF EditorColorPopover::toneRect(int row, int col) const {
    const qreal step = (kW - 2 * kPad) / 8.0;
    const qreal d = 24.0;
    return QRectF(kPad + col * step + (step - d) * 0.5, kContentY + 4.0 + row * 36.0, d, d);
}

int EditorColorPopover::paletteCount() const {
    return 4 + (m_userPalette.isEmpty() ? 0 : 1);
}

QRectF EditorColorPopover::paletteRowRect(int i) const {
    // Filas de paleta + una fila final para «Guardar mis colores».
    return QRectF(kPad, kContentY + i * 31.0, kW - 2 * kPad, 28.0);
}

QVector<QColor> EditorColorPopover::paletteColors(int i) const {
    if (i < 4) {
        QVector<QColor> out;
        for (const char* c : kPresets[i].colors)
            out.append(QColor(c));
        return out;
    }
    return m_userPalette;
}

QString EditorColorPopover::paletteName(int i) const {
    return i < 4 ? QString::fromUtf8(kPresets[i].name) : QStringLiteral("Mi paleta");
}

QRectF EditorColorPopover::svRect() const {
    return QRectF(kPad, kContentY + 2.0, kW - 2 * kPad, 142.0);
}

QRectF EditorColorPopover::hueRect() const {
    return QRectF(kPad, kContentY + 158.0, kW - 2 * kPad, 14.0);
}

void EditorColorPopover::pickColor(const QColor& c, bool commit) {
    setColor(c);
    if (m_paletteMode && m_activeSlot >= 0 && m_activeSlot < m_barColors.size())
        m_barColors[m_activeSlot] = m_color;
    emit colorPicked(m_color);
    if (commit)
        emit colorCommitted(m_color);
}

void EditorColorPopover::rebuildSvCache() {
    const QRectF sv = svRect();
    const int w = std::max(1, int(sv.width()));
    const int h = std::max(1, int(sv.height()));
    if (!m_svCache.isNull() && m_svCache.width() == w && m_svCache.height() == h &&
        std::abs(m_cachedHue - m_hue) < 1e-4) {
        return;
    }
    m_svCache = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < h; ++y) {
        const qreal val = 1.0 - qreal(y) / std::max(1, h - 1);
        auto* row = reinterpret_cast<QRgb*>(m_svCache.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const qreal sat = qreal(x) / std::max(1, w - 1);
            row[x] = QColor::fromHsvF(float(m_hue), float(sat), float(val)).rgba();
        }
    }
    m_cachedHue = m_hue;
}

void EditorColorPopover::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    // Cabecera: los 5 colores de la barra (el que se edita, marcado) o un título.
    if (m_paletteMode && !m_barColors.isEmpty()) {
        for (int i = 0; i < m_barColors.size(); ++i) {
            const QRectF r = slotRect(i);
            if (i == m_activeSlot) {
                p.setPen(QPen(m_pal.accent, 2.4));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(r.adjusted(-3.5, -3.5, 3.5, 3.5));
            } else if (r.adjusted(-3, -3, 3, 3).contains(m_hoverPos)) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.hover);
                p.drawEllipse(r.adjusted(-4, -4, 4, 4));
            }
            p.setPen(QPen(QColor(127, 127, 127, 90), 1.0));
            p.setBrush(m_barColors.at(i));
            p.drawEllipse(r);
        }
    } else {
        p.setFont(editorFont(13.0, QFont::Bold));
        p.setPen(m_pal.text);
        p.drawText(QRectF(kPad, 14.0, 150.0, 30.0), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("Color"));
    }

    // Pestañas (control segmentado).
    const QVector<Tab> tabs = visibleTabs();
    const QRectF track(kPad, kTabsY, kW - 2 * kPad, 32.0);
    p.setPen(Qt::NoPen);
    p.setBrush(m_pal.hover);
    p.drawRoundedRect(track, 9.0, 9.0);
    for (int i = 0; i < tabs.size(); ++i) {
        const QRectF r = tabRect(i);
        const bool on = (tabs.at(i) == m_tab);
        if (on) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.surfaceSolid);
            p.drawRoundedRect(r.adjusted(3, 3, -3, -3), 7.0, 7.0);
        }
        static const char* const names[3] = {"Tonos", "Paletas", "Personalizado"};
        p.setFont(editorFont(11.5, on ? QFont::DemiBold : QFont::Medium));
        p.setPen(on ? m_pal.text : m_pal.muted);
        p.drawText(r, Qt::AlignCenter, QString::fromUtf8(names[int(tabs.at(i))]));
    }

    if (m_tab == Tab::Tones) {
        for (int row = 0; row < 5; ++row) {
            for (int col = 0; col < 8; ++col) {
                const QRectF r = toneRect(row, col);
                const QColor c(kTones[row][col]);
                const bool on = sameColor(c, m_color);
                const bool hov = r.adjusted(-4, -4, 4, 4).contains(m_hoverPos);
                if (on) {
                    p.setPen(QPen(m_pal.text, 2.0));
                    p.setBrush(Qt::NoBrush);
                    p.drawEllipse(r.adjusted(-3.5, -3.5, 3.5, 3.5));
                }
                const QRectF dr = hov && !on ? r.adjusted(-2, -2, 2, 2) : r;
                p.setPen(QPen(QColor(127, 127, 127, 80), 1.0));
                p.setBrush(c);
                p.drawEllipse(dr);
            }
        }
    } else if (m_tab == Tab::Palettes) {
        const int n = paletteCount();
        for (int i = 0; i <= n; ++i) {
            const QRectF r = paletteRowRect(i);
            const bool hov = r.contains(m_hoverPos);
            const bool isSave = (i == n);
            const QVector<QColor> cols = isSave ? QVector<QColor>{} : paletteColors(i);
            bool current = !isSave && cols.size() == m_barColors.size();
            for (int k = 0; current && k < cols.size(); ++k)
                current = sameColor(cols.at(k), m_barColors.at(k));
            if (current || hov) {
                p.setPen(Qt::NoPen);
                QColor bg = current ? m_pal.accent : m_pal.hover;
                if (current)
                    bg.setAlphaF(0.18);
                p.setBrush(bg);
                p.drawRoundedRect(r, 8.0, 8.0);
            }
            if (isSave) {
                p.setFont(editorFont(11.5, QFont::DemiBold));
                p.setPen(m_pal.accent);
                p.drawText(r.adjusted(10, 0, -10, 0), Qt::AlignLeft | Qt::AlignVCenter,
                           m_userPalette.isEmpty() ? QStringLiteral("+  Guardar mis colores como paleta")
                                                   : QStringLiteral("+  Guardar mis colores (reemplaza «Mi paleta»)"));
                continue;
            }
            for (int k = 0; k < cols.size(); ++k) {
                p.setPen(QPen(QColor(127, 127, 127, 80), 1.0));
                p.setBrush(cols.at(k));
                p.drawEllipse(QRectF(r.left() + 8.0 + k * 19.0, r.center().y() - 8.0, 16.0, 16.0));
            }
            p.setFont(editorFont(12.0, current ? QFont::DemiBold : QFont::Medium));
            p.setPen(m_pal.text);
            p.drawText(QRectF(r.left() + 108.0, r.top(), r.width() - 112.0, r.height()),
                       Qt::AlignLeft | Qt::AlignVCenter, paletteName(i));
        }
    } else {
        rebuildSvCache();
        const QRectF sv = svRect();
        QPainterPath svClip;
        svClip.addRoundedRect(sv, 10.0, 10.0);
        p.save();
        p.setClipPath(svClip);
        p.drawImage(sv.topLeft(), m_svCache);
        p.restore();
        p.setPen(QPen(m_pal.border, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(sv, 10.0, 10.0);

        const QPointF thumb(sv.left() + m_sat * sv.width(), sv.top() + (1.0 - m_val) * sv.height());
        p.setPen(QPen(Qt::white, 2.2));
        p.setBrush(m_color);
        p.drawEllipse(thumb, 7.0, 7.0);

        const QRectF hue = hueRect();
        QLinearGradient hGrad(hue.topLeft(), hue.topRight());
        for (int i = 0; i <= 6; ++i)
            hGrad.setColorAt(i / 6.0, QColor::fromHsvF(i / 6.0f, 1.0f, 1.0f));
        p.setPen(QPen(m_pal.border, 1.0));
        p.setBrush(hGrad);
        p.drawRoundedRect(hue, 7.0, 7.0);
        const qreal hx = hue.left() + m_hue * hue.width();
        p.setPen(QPen(QColor(0, 0, 0, 90), 1.0));
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(hx, hue.center().y()), 9.0, 9.0);
    }
}

void EditorColorPopover::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    const QPointF pos = event->position();
    event->accept();

    if (m_paletteMode) {
        for (int i = 0; i < m_barColors.size(); ++i) {
            if (slotRect(i).adjusted(-4, -4, 4, 4).contains(pos)) {
                m_activeSlot = i;
                setColor(m_barColors.at(i));
                emit slotSelected(i);
                return;
            }
        }
    }
    const QVector<Tab> tabs = visibleTabs();
    for (int i = 0; i < tabs.size(); ++i) {
        if (tabRect(i).contains(pos)) {
            m_tab = tabs.at(i);
            update();
            return;
        }
    }

    if (m_tab == Tab::Tones) {
        for (int row = 0; row < 5; ++row)
            for (int col = 0; col < 8; ++col)
                if (toneRect(row, col).adjusted(-4, -4, 4, 4).contains(pos)) {
                    pickColor(QColor(kTones[row][col]), true);
                    return;
                }
    } else if (m_tab == Tab::Palettes) {
        const int n = paletteCount();
        for (int i = 0; i <= n; ++i) {
            if (!paletteRowRect(i).contains(pos))
                continue;
            if (i == n) {
                if (m_barColors.size() == 5) {
                    QStringList names;
                    for (const QColor& c : m_barColors)
                        names << c.name(QColor::HexRgb);
                    writeAppSetting(kUserPaletteKey, names);
                    m_userPalette = m_barColors;
                    update();
                }
            } else {
                const QVector<QColor> cols = paletteColors(i);
                if (cols.size() == 5) {
                    m_barColors = cols;
                    if (m_activeSlot < cols.size())
                        setColor(cols.at(m_activeSlot));
                    emit paletteChosen(cols);
                    update();
                }
            }
            return;
        }
    } else {
        if (svRect().adjusted(-4, -4, 4, 4).contains(pos)) {
            m_drag = DragMode::SvSquare;
            updateFromSv(pos);
            return;
        }
        if (hueRect().adjusted(-6, -10, 6, 10).contains(pos)) {
            m_drag = DragMode::HueBar;
            updateFromHue(pos);
            return;
        }
    }
    EditorGlassCard::mousePressEvent(event);
}

void EditorColorPopover::mouseMoveEvent(QMouseEvent* event) {
    if (m_drag == DragMode::SvSquare) {
        updateFromSv(event->position());
        return;
    }
    if (m_drag == DragMode::HueBar) {
        updateFromHue(event->position());
        return;
    }
    m_hoverPos = event->position();
    bool over = false;
    for (int i = 0; !over && i < visibleTabs().size(); ++i)
        over = tabRect(i).contains(m_hoverPos);
    for (int i = 0; !over && m_paletteMode && i < m_barColors.size(); ++i)
        over = slotRect(i).adjusted(-4, -4, 4, 4).contains(m_hoverPos);
    if (!over && m_tab == Tab::Tones)
        for (int r = 0; !over && r < 5; ++r)
            for (int c = 0; !over && c < 8; ++c)
                over = toneRect(r, c).adjusted(-4, -4, 4, 4).contains(m_hoverPos);
    if (!over && m_tab == Tab::Palettes)
        for (int i = 0; !over && i <= paletteCount(); ++i)
            over = paletteRowRect(i).contains(m_hoverPos);
    if (!over && m_tab == Tab::Custom)
        over = svRect().contains(m_hoverPos) || hueRect().adjusted(-6, -10, 6, 10).contains(m_hoverPos);
    setCursor(over ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void EditorColorPopover::leaveEvent(QEvent* event) {
    m_hoverPos = QPointF(-1, -1);
    update();
    EditorGlassCard::leaveEvent(event);
}

void EditorColorPopover::mouseReleaseEvent(QMouseEvent*) {
    if (m_drag != DragMode::None) {
        m_drag = DragMode::None;
        emit colorCommitted(m_color);
    }
}

void EditorColorPopover::updateFromSv(const QPointF& pos) {
    const QRectF sv = svRect();
    m_sat = std::clamp((pos.x() - sv.left()) / sv.width(), 0.0, 1.0);
    m_val = std::clamp(1.0 - (pos.y() - sv.top()) / sv.height(), 0.0, 1.0);
    pickColor(QColor::fromHsvF(float(m_hue), float(m_sat), float(m_val)), false);
}

void EditorColorPopover::updateFromHue(const QPointF& pos) {
    const QRectF hue = hueRect();
    m_hue = std::clamp((pos.x() - hue.left()) / hue.width(), 0.0, 0.999);
    pickColor(QColor::fromHsvF(float(m_hue), float(m_sat), float(m_val)), false);
}

EditorFineWidthPopover::EditorFineWidthPopover(QWidget* parent)
    : EditorGlassCard(parent) {
    setRole(Role::PopoverSolid);
    setCornerRadius(16.0);
    setFixedSize(220, 76);
    hide();

    m_slider = new EditorSlider(this);
    m_slider->setGeometry(14, 44, 192, 20);
    connect(m_slider, &EditorSlider::valueChanged, this, [this](double val) {
        m_widthMm = val;
        update();
        emit widthChanged(m_widthMm);
    });
}

void EditorFineWidthPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    if (m_slider)
        m_slider->applyEditorTheme(dark);
}

void EditorFineWidthPopover::configure(ToolType tool, double mm) {
    m_tool = tool;
    if (tool == ToolType::Highlighter) {
        m_minMm = 4.0;
        m_maxMm = 24.0;
        m_stepMm = 1.0;
    } else if (tool == ToolType::Eraser) {
        m_minMm = 4.0;
        m_maxMm = 40.0;
        m_stepMm = 1.0;
    } else {
#ifdef Q_OS_ANDROID
        m_minMm = 0.2;
        m_maxMm = 6.0;
        m_stepMm = 0.1;
#else
        m_minMm = 0.5;
        m_maxMm = 8.0;
        m_stepMm = 0.2;
#endif
    }
    m_widthMm = std::clamp(mm, m_minMm, m_maxMm);
    m_slider->setRange(m_minMm, m_maxMm, m_stepMm);
    m_slider->setValue(m_widthMm);
    update();
}

void EditorFineWidthPopover::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.setFont(editorFont(12.5, QFont::Bold));
    p.setPen(m_pal.text);
    p.drawText(QRectF(14.0, 12.0, 130.0, 22.0), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("Grosor exacto"));

    p.setFont(editorFont(11.5, QFont::DemiBold));
    p.setPen(m_pal.muted);
    const QString lbl = QString::number(m_widthMm, 'f', m_stepMm < 1.0 ? 1 : 0) + QStringLiteral(" mm");
    p.drawText(QRectF(138.0, 12.0, 68.0, 22.0), Qt::AlignRight | Qt::AlignVCenter, lbl);
}

} // namespace finily
