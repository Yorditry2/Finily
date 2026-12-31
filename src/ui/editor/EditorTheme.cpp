#include <limits>
#include "ui/editor/EditorTheme.h"

#include "core/Utils.h"
#include "engine/InkEngine.h"
#include "ui/UiIcons.h"
#include "ui/home/HomeTheme.h"

#include <QApplication>
#include <QConicalGradient>
#include <QDateTime>
#include <QFontMetricsF>
#include <QGraphicsEffect>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTabletEvent>
#include <QVariantAnimation>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace finily {

EditorPalette editorPaletteFor(bool dark) {
    const tokens::Palette t = tokens::paletteFor(dark);
    EditorPalette pal;
    pal.bg = t.bg;
    pal.surfaceSolid = pal.panel = t.surface;
    pal.subtle = t.raised;
    pal.grouped = dark ? t.surface : t.raised;
    pal.card = dark ? t.raised : t.surface;
    pal.border = pal.borderSoft = t.borderPop;
    pal.checkOff = dark ? QColor(255, 255, 255, 72) : QColor(0, 0, 0, 64);
    pal.text = pal.icon = t.text;
    pal.muted = pal.text2 = t.muted;
    pal.hover = pal.fill1 = t.hover;
    pal.fill2 = t.soft;
    pal.sep = t.border;
    pal.segThumb = t.knob;
    pal.accent = t.accent;
    pal.accentFg = t.accentFg;
    pal.accentText = t.accentText;
    pal.danger = t.danger;
    pal.unsavedAmber = QColor("#F59E0B");
    pal.selectionBlue = kMarkBlue;
    pal.veil = t.scrim;
    return pal;
}

QFont editorFont(qreal px, int weight) {
    QFont f = QApplication::font();
    f.setPixelSize(std::max(1, int(std::lround(px))));
    f.setWeight(QFont::Weight(weight));
    return f;
}

QFont editorTabularFont(qreal px, int weight) {
    QFont f = editorFont(px, weight);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    f.setFeature(QFont::Tag("tnum"), 1);
#endif
    return f;
}

QColor resolveAdaptableInkColor(const QColor& stored, bool sheetDark) {
    const QString hex = stored.name(QColor::HexRgb).toLower();
    if (sheetDark && (hex == QLatin1String("#18181b") || hex == QLatin1String("#0f172a")))
        return QColor("#F4F4F5");
    if (!sheetDark && (hex == QLatin1String("#f4f4f5") || hex == QLatin1String("#f8fafc")))
        return QColor("#18181B");
    return stored;
}

QColor inkOnPanel(const QColor& ink, const EditorPalette& pal) {
    const auto lum = [](const QColor& c) {
        return 0.299 * c.redF() + 0.587 * c.greenF() + 0.114 * c.blueF();
    };
    return std::abs(lum(ink) - lum(pal.panel)) < 0.09 ? pal.text : ink;
}

QString editorSearchKey(const QString& text) {
    QString out;
    const QString split = text.toLower().normalized(QString::NormalizationForm_D);
    out.reserve(split.size());
    for (const QChar c : split)
        if (c.category() != QChar::Mark_NonSpacing)
            out.append(c);
    return out;
}

void paintEditorSwatch(QPainter& p, const QRectF& circleRect, const QColor& color,
                       bool active, const EditorPalette& pal) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const bool dark = pal.text.lightness() > 128;
    const qreal lum = 0.299 * color.red() + 0.587 * color.green() + 0.114 * color.blue();
    if (active) {
        const QColor ring = (lum > 235.0 || (lum < 45.0 && dark)) ? pal.text2 : color;
        p.setPen(QPen(ring, 2.5));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(circleRect.adjusted(-1.0, -1.0, 1.0, 1.0));
        const QRectF inner = circleRect.adjusted(2.2, 2.2, -2.2, -2.2);
        p.setPen(QPen(dark ? QColor(255, 255, 255, 51) : QColor(0, 0, 0, 41), 0.75));
        p.setBrush(color);
        p.drawEllipse(inner);
    } else {
        // El blanco sobre la barra blanca (o el negro sobre la oscura) necesita un borde que se vea.
        const bool faint = dark ? lum < 60.0 : lum > 225.0;
        p.setPen(faint ? QPen(pal.text2, 1.25) : QPen(dark ? QColor(255, 255, 255, 51) : QColor(0, 0, 0, 41), 0.75));
        p.setBrush(color);
        p.drawEllipse(circleRect);
    }
    p.restore();
}

void paintMenuChevron(QPainter& p, const QPointF& center, qreal size, const QColor& color) {
    const qreal u = size / 24.0;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(color, 2.2 * u, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolyline(QPolygonF{center + QPointF(-6 * u, -3 * u), center + QPointF(0, 3 * u), center + QPointF(6 * u, -3 * u)});
    p.restore();
}

void paintShapeVariantGlyph(QPainter& p, const QRectF& box, ShapeFamily family,
                            int variant, const QColor& color) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    QColor fillCol = color;
    fillCol.setAlphaF(0.14);
    QPen strokePen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);

    auto drawNormalizedPoly = [&](const QVector<QPointF>& pts) {
        if (pts.isEmpty())
            return;
        qreal minX = pts[0].x(), maxX = pts[0].x();
        qreal minY = pts[0].y(), maxY = pts[0].y();
        for (const auto& pt : pts) {
            minX = std::min(minX, pt.x());
            maxX = std::max(maxX, pt.x());
            minY = std::min(minY, pt.y());
            maxY = std::max(maxY, pt.y());
        }
        const qreal w = std::max<qreal>(1e-4, maxX - minX);
        const qreal h = std::max<qreal>(1e-4, maxY - minY);
        const qreal avail = std::max<qreal>(4.0, std::min(box.width(), box.height()) - 5.0);
        const qreal s = avail / std::max(w, h);
        const qreal ox = box.center().x() - (w * s) * 0.5;
        const qreal oy = box.center().y() - (h * s) * 0.5;

        QPainterPath path;
        for (int i = 0; i < pts.size(); ++i) {
            const QPointF sp(ox + (pts[i].x() - minX) * s, oy + (pts[i].y() - minY) * s);
            if (i == 0) path.moveTo(sp);
            else path.lineTo(sp);
        }
        path.closeSubpath();
        p.setPen(strokePen);
        p.setBrush(fillCol);
        p.drawPath(path);
    };

    if (family == ShapeFamily::Quad) {
        switch (variant) {
        case 1: // Cuadrado
            drawNormalizedPoly({{380, 140}, {520, 140}, {520, 280}, {380, 280}});
            break;
        case 2: // Rombo
            drawNormalizedPoly({{450, 125}, {565, 215}, {450, 305}, {335, 215}});
            break;
        case 3: // Paralelogramo
            drawNormalizedPoly({{380, 150}, {590, 150}, {530, 290}, {320, 290}});
            break;
        case 4: // Trapecio isósceles
            drawNormalizedPoly({{395, 150}, {505, 150}, {585, 290}, {315, 290}});
            break;
        case 5: // Trapecio rectángulo
            drawNormalizedPoly({{330, 150}, {480, 150}, {580, 290}, {330, 290}});
            break;
        case 6: // Trapezoide
            drawNormalizedPoly({{370, 160}, {545, 130}, {590, 290}, {330, 275}});
            break;
        default: // 0 Rectángulo
            drawNormalizedPoly({{330, 150}, {570, 150}, {570, 290}, {330, 290}});
            break;
        }
    } else if (family == ShapeFamily::Triangle) {
        switch (variant) {
        case 1: // Isósceles
            drawNormalizedPoly({{340, 295}, {560, 295}, {450, 125}});
            break;
        case 2: // Rectángulo
            drawNormalizedPoly({{360, 295}, {570, 295}, {360, 140}});
            break;
        case 3: // Equilátero
            drawNormalizedPoly({{355, 300}, {545, 300}, {450, 135.5}});
            break;
        default: // 0 Libre
            drawNormalizedPoly({{335, 290}, {575, 290}, {420, 135}});
            break;
        }
    } else if (family == ShapeFamily::Polygon) {
        const int n = std::clamp(variant, 3, 12);
        QVector<QPointF> pts;
        pts.reserve(n);
        for (int i = 0; i < n; ++i) {
            const double a = i * 2.0 * 3.14159265358979 / double(n);
            pts.append(QPointF(std::sin(a) * 10.0, -std::cos(a) * 10.0));
        }
        drawNormalizedPoly(pts);
    } else if (family == ShapeFamily::Circle) {
        const qreal unit = std::min(box.width(), box.height()) / 24.0;
        const QPointF c = box.center();
        p.setPen(strokePen);
        p.setBrush(fillCol);
        if (variant == 3) {
            p.drawEllipse(c, 10.0 * unit, 6.5 * unit);
        } else {
            p.drawEllipse(c, 8.5 * unit, 8.5 * unit);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(c, 1.3 * unit, 1.3 * unit);
    }

    p.restore();
}

void paintLineEndingGlyph(QPainter& p, const QRectF& box, int endingVariant, const QColor& color) {
    // 0 = Sin punta, 1 = Flecha, 2 = Doble flecha, 3 = Cota
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal u = std::min(box.width(), box.height()) / 24.0;
    const qreal ox = box.center().x() - 12.0 * u;
    const qreal oy = box.center().y() - 12.0 * u;
    auto pt = [&](qreal x, qreal y) { return QPointF(ox + x * u, oy + y * u); };

    p.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawLine(pt(3, 12), pt(21, 12));

    if (endingVariant == 1 || endingVariant == 2 || endingVariant == 3) {
        p.drawLine(pt(21, 12), pt(16, 8));
        p.drawLine(pt(21, 12), pt(16, 16));
    }
    if (endingVariant == 2 || endingVariant == 3) {
        p.drawLine(pt(3, 12), pt(8, 8));
        p.drawLine(pt(3, 12), pt(8, 16));
    }
    if (endingVariant == 3) {
        p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(pt(3, 6), pt(3, 18));
        p.drawLine(pt(21, 6), pt(21, 18));
    }
    p.restore();
}

void paintPenBrushSample(QPainter& p, const QRectF& box, int tipId, qreal mm, const QColor& color,
                         double pressureSensitivity) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal x0 = box.left() + 2.0;
    const qreal x1 = box.right() - 2.0;
    const qreal cy = box.center().y();
    const qreal amp = box.height() * 0.28;

    Stroke sample;
    sample.id = QStringLiteral("preview");
    sample.tool = ToolType::Pen;
    sample.tipStyle = tipId;
    sample.color = color;
    sample.size = std::clamp<double>(mm * 1.35, 1.3, 14.0);
    sample.linePattern = LinePattern::Solid;
    sample.hasHardwarePressure = true;
    sample.pressureSensitivity = pressureSensitivity;
    sample.opacity = 1.0;

    constexpr int kSteps = 32;
    sample.points.reserve(kSteps + 1);
    for (int i = 0; i <= kSteps; ++i) {
        const qreal t = qreal(i) / kSteps;
        const qreal x = x0 + (x1 - x0) * t;
        const qreal y = cy - std::sin(t * 6.28318530718) * amp;
        const double endFade = std::clamp(std::min(t, 1.0 - t) / 0.14, 0.25, 1.0);
        const double pressure =
            (0.20 + 0.78 * std::abs(std::sin(t * 5.6))) * endFade;
        sample.points.push_back({x, y, pressure, qint64(i) * 8, 0.0, 0.0});
    }
    drawStroke(p, sample, false);
    p.restore();
}

void paintEditorKnob(QPainter& p, const QPointF& center, qreal radius) {
    p.save();
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 56)); // filo: en claro, un botón blanco sobre blanco se pierde
    p.drawEllipse(center, radius + 0.75, radius + 0.75);
    p.setBrush(Qt::white);
    p.drawEllipse(center, radius, radius);
    p.restore();
}

QString editorScrollAreaStyle(bool dark) {
    const QString thumb = dark ? QStringLiteral("rgba(255, 255, 255, 56)")
                               : QStringLiteral("rgba(24, 24, 27, 48)");
    const QString thumbHover = dark ? QStringLiteral("rgba(255, 255, 255, 102)")
                                    : QStringLiteral("rgba(24, 24, 27, 92)");
    return QStringLiteral(
               "QScrollArea { background: transparent; border: none; }"
               "QScrollBar:vertical { background: transparent; width: 6px; margin: 4px 1px 4px 1px; }"
               "QScrollBar::handle:vertical { background: %1; min-height: 28px; border-radius: 3px; }"
               "QScrollBar::handle:vertical:hover { background: %2; }"
               "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical,"
               "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; height: 0px; }")
        .arg(thumb, thumbHover);
}

// ---------------- EditorGlassCard ----------------

EditorGlassCard::EditorGlassCard(QWidget* parent)
    : QWidget(parent) {
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_StyledBackground, false);
    setAutoFillBackground(false);
    setFocusPolicy(Qt::NoFocus);
    m_pal = editorPaletteFor(false);
}

void EditorGlassCard::setCornerRadius(qreal radius) {
    m_radius = radius;
    update();
}

void EditorGlassCard::setDark(bool dark) {
    applyEditorTheme(dark);
}

void EditorGlassCard::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    update();
}

void EditorGlassCard::paintEvent(QPaintEvent*) {
    if (width() < 2 || height() < 2)
        return;
    QPainter p(this);
    paintCard(p);
}

void EditorGlassCard::paintCard(QPainter& p) const {
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(m_grouped ? m_pal.grouped : m_pal.panel);
    p.setPen(QPen(m_pal.border, 1.0));
    if (m_radius <= 0.0) { // a pantalla completa no hay borde que marcar
        p.fillRect(rect(), p.brush());
        return;
    }
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), m_radius, m_radius);
}

// Lo que se toca en un panel se queda en él: si siguiera hacia atrás, contaría como tocar fuera
// y cerraría el menú antes de elegir.
void EditorGlassCard::mousePressEvent(QMouseEvent* event) {
    event->accept();
}

void EditorGlassCard::tabletEvent(QTabletEvent* event) {
    event->ignore();
}

// ---------------- EditorLineEdit ----------------

EditorLineEdit::EditorLineEdit(QWidget* parent)
    : QLineEdit(parent) {
    setFont(editorFont(13.0, QFont::Medium));
    applyEditorTheme(false);
}

void EditorLineEdit::applyEditorTheme(bool dark) {
    const EditorPalette pal = editorPaletteFor(dark);
    setStyleSheet(QStringLiteral(
        "QLineEdit {"
        "  background: %1;"
        "  color: %2;"
        "  border: 1px solid %3;"
        "  border-radius: 7px;"
        "  padding: 4px 8px;"
        "  selection-background-color: rgba(10,132,255,0.24);"
        "  selection-color: %2;"
        "}"
        "QLineEdit:focus {"
        "  border: 1px solid %2;"
        "}")
                      .arg(pal.subtle.name(QColor::HexArgb),
                           pal.text.name(QColor::HexRgb),
                           pal.border.name(QColor::HexArgb)));
}

bool EditorLineEdit::event(QEvent* e) {
    if (e->type() == QEvent::ShortcutOverride) {
        auto* ke = static_cast<QKeyEvent*>(e);
        const int k = ke->key();
        const auto mods = ke->modifiers();
        if (mods == Qt::NoModifier || mods == Qt::ShiftModifier) {
            if ((k >= Qt::Key_A && k <= Qt::Key_Z) || (k >= Qt::Key_0 && k <= Qt::Key_9) ||
                k == Qt::Key_Space || k == Qt::Key_Tab || k == Qt::Key_Backtab ||
                k == Qt::Key_Backspace || k == Qt::Key_Delete ||
                k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Escape) {
                ke->accept();
                return true;
            }
        } else if (mods.testFlag(Qt::ControlModifier) && !mods.testFlag(Qt::AltModifier)) {
            if (k == Qt::Key_C || k == Qt::Key_V || k == Qt::Key_X ||
                k == Qt::Key_A || k == Qt::Key_Z || k == Qt::Key_Y) {
                ke->accept();
                return true;
            }
        }
    }
    return QLineEdit::event(e);
}

// ---------------- EditorSearchField ----------------

EditorSearchField::EditorSearchField(const QString& placeholder, QWidget* parent)
    : EditorLineEdit(parent) {
    setPlaceholderText(placeholder);
    setFont(editorFont(15.0, QFont::Medium));
    setFixedHeight(42);
    connect(this, &QLineEdit::textChanged, this, [this] { update(); });
    applySearchTheme(false);
}

void EditorSearchField::setLook(qreal iconX, qreal iconSize, int radius) {
    m_iconX = iconX;
    m_iconSize = iconSize;
    m_radius = radius;
    applySearchTheme(m_dark);
}

void EditorSearchField::setSolid(bool solid) {
    m_solid = solid;
    applySearchTheme(m_dark);
}

void EditorSearchField::applySearchTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    QPalette pal = palette();
    pal.setColor(QPalette::PlaceholderText, m_pal.text2);
    setStyleSheet(QStringLiteral("QLineEdit { background: %1; color: %2; border: none; border-radius: %4px;"
                                 " padding: 0px 36px 1px %5px; placeholder-text-color: %3;"
                                 " selection-background-color: rgba(10,132,255,0.24); selection-color: %2; }")
                      .arg((m_solid ? m_pal.surfaceSolid : m_pal.fill1).name(QColor::HexArgb), m_pal.text.name(),
                           m_pal.text2.name(QColor::HexArgb))
                      .arg(m_radius)
                      .arg(qRound(m_iconSize > 0.0 ? m_iconX + m_iconSize + 8.0 : m_iconX)));
    setPalette(pal);
}

QRectF EditorSearchField::clearRect() const {
    return QRectF(width() - 34.0, 0.0, 34.0, height());
}

void EditorSearchField::paintEvent(QPaintEvent* e) {
    EditorLineEdit::paintEvent(e);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (m_iconSize > 0.0)
        paintUiIcon(&p, QRectF(m_iconX, height() * 0.5 - m_iconSize * 0.5, m_iconSize, m_iconSize), QStringLiteral("search"), m_pal.text2);
    if (!text().isEmpty())
        paintUiIcon(&p, QRectF(clearRect().center() - QPointF(8.0, 7.0), QSizeF(14.0, 14.0)),
                    QStringLiteral("x"), m_pal.text2);
}

void EditorSearchField::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape) {
        if (text().isEmpty())
            emit escapePressed();
        else
            clear();
        e->accept();
        return;
    }
    EditorLineEdit::keyPressEvent(e);
}

void EditorSearchField::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && !text().isEmpty() && clearRect().contains(e->position())) {
        clear();
        return;
    }
    EditorLineEdit::mousePressEvent(e);
}

// ---------------- EditorIconButton ----------------

EditorIconButton::EditorIconButton(const QString& iconName, const QString& iconPack, QWidget* parent)
    : QWidget(parent),
      m_iconName(iconName),
      m_iconPack(iconPack) {
    setFixedSize(34, 34);
    setCursor(Qt::PointingHandCursor);
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_StyledBackground, false);
    m_pal = editorPaletteFor(false);
}

void EditorIconButton::setIcon(const QString& name, const QString& pack) {
    m_iconName = name;
    m_iconPack = pack;
    update();
}

void EditorIconButton::setActive(bool active) {
    if (m_active == active)
        return;
    m_active = active;
    update();
}

void EditorIconButton::setDanger(bool danger) {
    m_danger = danger;
    update();
}

void EditorIconButton::setRound(bool round) {
    m_round = round;
    update();
}

void EditorIconButton::setIconSizePx(qreal px) {
    m_iconPx = px;
    update();
}

void EditorIconButton::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    update();
}

void EditorIconButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    QRectF r(rect());
    if (m_pressed && m_enabled) {
        p.translate(r.center());
        p.scale(0.95, 0.95);
        p.translate(-r.center());
    }

    const qreal rad = m_round ? width() * 0.5 : (width() <= 28) ? 8.0 : 9.0;
    if (m_active) {
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.accent);
        p.drawRoundedRect(r, rad, rad);
    } else if (m_round || (m_hovered && m_enabled)) {
        p.setPen(Qt::NoPen);
        p.setBrush(!m_round ? m_pal.hover : m_hovered && m_enabled ? m_pal.fill2 : m_pal.fill1);
        p.drawRoundedRect(r, rad, rad);
    }

    QColor fg = m_active ? m_pal.accentFg : (m_danger ? m_pal.danger : m_pal.icon);
    if (!m_enabled)
        fg.setAlphaF(0.32);

    const QRectF ir(r.center().x() - m_iconPx * 0.5, r.center().y() - m_iconPx * 0.5, m_iconPx, m_iconPx);
    if (!m_iconName.isEmpty())
        paintUiIcon(&p, ir, m_iconName, fg, m_iconPack);

}

void EditorIconButton::enterEvent(QEnterEvent*) {
    m_hovered = true;
    update();
}

void EditorIconButton::leaveEvent(QEvent*) {
    m_hovered = false;
    m_pressed = false;
    update();
}

void EditorIconButton::mousePressEvent(QMouseEvent* e) {
    if (!m_enabled)
        return;
    if (e->button() == Qt::LeftButton) {
        m_pressed = true;
        update();
    } else if (e->button() == Qt::RightButton) {
        emit rightClicked(e->globalPosition().toPoint());
    }
}

void EditorIconButton::mouseReleaseEvent(QMouseEvent* e) {
    const bool wasPressed = m_pressed;
    m_pressed = false;
    update();
    if (m_enabled && wasPressed && e->button() == Qt::LeftButton && rect().contains(e->pos()))
        emit clicked();
}

void EditorIconButton::tabletEvent(QTabletEvent* e) {
    e->ignore();
}

// ---------------- EditorSegControl ----------------

EditorSegControl::EditorSegControl(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    setFixedHeight(34);
    m_pal = editorPaletteFor(false);
}

void EditorSegControl::setOptions(const QStringList& labels) {
    m_labels = labels;
    m_current = std::clamp(m_current, 0, std::max(0, int(m_labels.size()) - 1));
    m_animPos = qreal(m_current);
    updateGeometry();
    update();
}

void EditorSegControl::setLabels(const QStringList& labels) {
    if (labels.size() != m_labels.size())
        setOptions(labels);
    m_labels = labels;
    update();
}

void EditorSegControl::setCurrentIndex(int index) {
    if (m_labels.isEmpty())
        return;
    const int clamped = (index < 0) ? -1 : std::clamp(index, 0, int(m_labels.size()) - 1);
    if (m_current == clamped)
        return;
    m_current = clamped;
    const qreal target = qreal(std::max(0, clamped));
    if (m_anim)
        m_anim->stop();
    if (!isVisible()) {
        m_animPos = target;
        update();
        return;
    }
    if (!m_anim) {
        m_anim = new QVariantAnimation(this);
        m_anim->setDuration(tokens::motion::Slide);
        m_anim->setEasingCurve(tokens::motion::easeOut());
        connect(m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            m_animPos = v.toReal();
            update();
        });
    }
    m_anim->setStartValue(m_animPos);
    m_anim->setEndValue(target);
    m_anim->start();
}

void EditorSegControl::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    update();
}

QSize EditorSegControl::sizeHint() const {
    const QFontMetricsF fm(editorFont(11.0, QFont::DemiBold));
    qreal total = 8.0;
    for (const QString& lbl : m_labels)
        total += std::max<qreal>(44.0, std::ceil(fm.horizontalAdvance(lbl)) + 20.0);
    return {int(std::ceil(total)), 30};
}

QSize EditorSegControl::minimumSizeHint() const {
    return {std::max(80, int(m_labels.size()) * 38), 30};
}

int EditorSegControl::indexAt(const QPointF& pos) const {
    if (m_labels.isEmpty() || width() <= 4)
        return -1;
    const qreal cellW = (width() - 4.0) / qreal(m_labels.size());
    const int idx = int((pos.x() - 2.0) / cellW);
    return (idx >= 0 && idx < m_labels.size()) ? idx : -1;
}

void EditorSegControl::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF track(rect());
    p.setPen(Qt::NoPen);
    p.setBrush(m_strong ? m_pal.fill2 : m_pal.fill1);
    p.drawRoundedRect(track, track.height() * 0.5, track.height() * 0.5);

    if (m_labels.isEmpty())
        return;

    const qreal pad = 3.0;
    const qreal cellW = (track.width() - pad * 2.0) / qreal(m_labels.size());
    const qreal rad = track.height() * 0.5 - pad;

    // Pastilla que se desliza con muelle
    if (m_current >= 0) {
        const QRectF ind(std::min(pad + m_animPos * cellW, track.width() - pad - cellW * 0.96), pad,
                         cellW, track.height() - pad * 2.0);
        p.setBrush(QColor(0, 0, 0, m_dark ? 40 : 28));
        p.drawRoundedRect(ind.translated(0.0, 1.0), rad, rad);
        p.setBrush(m_pal.segThumb);
        p.drawRoundedRect(ind, rad, rad);
    }

    const qreal px = height() >= 34 ? 14.0 : 12.5;
    for (int i = 0; i < m_labels.size(); ++i) {
        const QRectF cell(pad + i * cellW, pad, cellW, track.height() - pad * 2.0);
        const bool on = (i == m_current);
        p.setFont(editorFont(px, on ? QFont::DemiBold : QFont::Medium));
        p.setPen(on || i == m_hovered ? m_pal.text : m_pal.text2);
        p.drawText(cell, Qt::AlignCenter, m_labels.at(i));
    }
}

void EditorSegControl::mouseMoveEvent(QMouseEvent* e) {
    const int idx = indexAt(e->position());
    if (idx != m_hovered) {
        m_hovered = idx;
        update();
    }
}

void EditorSegControl::leaveEvent(QEvent*) {
    m_hovered = -1;
    update();
}

void EditorSegControl::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton)
        return;
    const int idx = indexAt(e->position());
    if (idx >= 0 && idx != m_current) {
        setCurrentIndex(idx);
        emit currentIndexChanged(idx);
    }
}

void EditorSegControl::tabletEvent(QTabletEvent* e) {
    e->ignore();
}

// ---------------- EditorChipButton ----------------

EditorChipButton::EditorChipButton(const QString& text, QWidget* parent)
    : QWidget(parent),
      m_text(text) {
    setCursor(Qt::PointingHandCursor);
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    setFixedHeight(27);
    m_pal = editorPaletteFor(false);
}

void EditorChipButton::setText(const QString& text) {
    m_text = text;
    updateGeometry();
    update();
}

void EditorChipButton::setChecked(bool checked) {
    if (m_checked == checked)
        return;
    m_checked = checked;
    update();
}

void EditorChipButton::setIcon(const QString& name, const QString& pack) {
    m_iconName = name;
    m_iconPack = pack;
    updateGeometry();
    update();
}

void EditorChipButton::setDotColor(const QColor& color) {
    m_dotColor = color;
    updateGeometry();
    update();
}

void EditorChipButton::setDanger(bool danger) {
    m_danger = danger;
    update();
}

void EditorChipButton::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    update();
}

QSize EditorChipButton::sizeHint() const {
    const QFontMetricsF fm(editorFont(14.0, m_checked ? QFont::DemiBold : QFont::Medium));
    const qreal w = 26.0 + std::ceil(fm.horizontalAdvance(m_text)) + (m_iconName.isEmpty() ? 0.0 : 28.0)
        + (m_dotColor.isValid() ? 22.0 : 0.0);
    return {int(std::ceil(w)), 38};
}

QSize EditorChipButton::minimumSizeHint() const {
    return sizeHint();
}

void EditorChipButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF r(rect());
    if (m_checked || m_hovered) {
        p.setPen(Qt::NoPen);
        p.setBrush(m_checked ? m_pal.accent : m_pal.hover);
        p.drawRoundedRect(r, r.height() * 0.5, r.height() * 0.5);
    }
    const QColor ink = m_checked ? m_pal.accentFg : (m_danger ? m_pal.danger : (m_hovered ? m_pal.text : m_pal.text2));
    p.setFont(editorFont(14.0, m_checked ? QFont::DemiBold : QFont::Medium));
    const qreal lead = (m_dotColor.isValid() ? 22.0 : 0.0) + (m_iconName.isEmpty() ? 0.0 : 28.0);
    // Icono y texto van juntos, centrados.
    qreal x = std::max(r.left() + 13.0, r.center().x() - (lead + QFontMetricsF(p.font()).horizontalAdvance(m_text)) * 0.5);
    if (m_dotColor.isValid()) {
        p.setPen(QPen(m_pal.sep, 1.0));
        p.setBrush(m_dotColor);
        p.drawEllipse(QRectF(x, r.center().y() - 7.0, 14.0, 14.0));
        x += 22.0;
    }
    if (!m_iconName.isEmpty()) {
        paintUiIcon(&p, QRectF(x, r.center().y() - 10.0, 20.0, 20.0), m_iconName, ink, m_iconPack);
        x += 28.0;
    }
    p.setPen(ink);
    p.drawText(QRectF(x, r.top(), r.right() - 8.0 - x, r.height()), Qt::AlignLeft | Qt::AlignVCenter, m_text);
}

void EditorChipButton::enterEvent(QEnterEvent*) {
    m_hovered = true;
    update();
}

void EditorChipButton::leaveEvent(QEvent*) {
    m_hovered = false;
    update();
}

void EditorChipButton::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton || !rect().contains(e->pos()))
        return;
    if (m_checkable) {
        m_checked = !m_checked;
        update();
        emit toggled(m_checked);
    }
    emit clicked();
}

void EditorChipButton::tabletEvent(QTabletEvent* e) {
    e->ignore();
}

// ---------------- EditorSlider ----------------

// Un solo estilo y tamaño para todos los deslizadores del editor.
EditorSlider::EditorSlider(QWidget* parent)
    : QWidget(parent) {
    setFixedHeight(22);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    m_pal = editorPaletteFor(false);
}

void EditorSlider::setRange(double minVal, double maxVal, double step) {
    m_min = minVal;
    m_max = std::max(minVal + 0.0001, maxVal);
    m_step = std::max(0.0001, step);
    setValue(m_value);
}

void EditorSlider::setValue(double value) {
    // Los valores heredados pueden exceder la pista. Solo el gesto aplica los límites.
    const double clamped = value;
    if (std::abs(clamped - m_value) < 1e-6)
        return;
    m_value = clamped;
    update();
}

void EditorSlider::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    update();
}

void EditorSlider::setFillColor(const QColor& color) {
    if (m_fill == color)
        return;
    m_fill = color;
    update();
}

qreal EditorSlider::knobRadius() const {
    return 8.0;
}

void EditorSlider::updateFromX(qreal x) {
    const qreal left = knobRadius() + 1.0;
    const qreal right = std::max<qreal>(left + 1.0, width() - left);
    const double t = std::clamp((x - left) / (right - left), 0.0, 1.0);
    double raw = m_min + t * (m_max - m_min);
    if (m_step > 0.0)
        raw = m_min + std::round((raw - m_min) / m_step) * m_step;
    raw = std::clamp(raw, m_min, m_max);
    if (std::abs(raw - m_value) >= 1e-6) {
        m_value = raw;
        update();
        emit valueChanged(m_value);
    }
}

void EditorSlider::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const qreal kr = knobRadius();
    const qreal left = kr + 1.0;
    const qreal right = std::max<qreal>(left + 1.0, width() - left);
    const qreal cy = height() * 0.5;
    const qreal frac = std::clamp((m_value - m_min) / (m_max - m_min), 0.0, 1.0);
    const qreal knobX = left + frac * (right - left);

    p.setPen(Qt::NoPen);
    p.setBrush(m_pal.fill2);
    p.drawRoundedRect(QRectF(0.0, cy - 2.0, width(), 4.0), 2.0, 2.0);
    p.setBrush(m_fill.isValid() ? m_fill : m_pal.accent);
    p.drawRoundedRect(QRectF(0.0, cy - 2.0, std::max<qreal>(4.0, knobX), 4.0), 2.0, 2.0);

    paintEditorKnob(p, QPointF(knobX, cy), kr);
}

void EditorSlider::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton) {
        m_dragging = true;
        updateFromX(e->position().x());
    }
}

void EditorSlider::mouseMoveEvent(QMouseEvent* e) {
    if (m_dragging)
        updateFromX(e->position().x());
}

void EditorSlider::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && m_dragging) {
        m_dragging = false; // el valor es el último que se vio
        emit released(m_value);
    }
}

void EditorSlider::tabletEvent(QTabletEvent* e) {
    e->ignore();
}

// ---------------- EditorScrollView ----------------

EditorScrollView::EditorScrollView(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    m_pal = editorPaletteFor(false);
}

void EditorScrollView::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    update();
}

qreal EditorScrollView::maxOffset() const {
    return std::max(0.0, m_contentH - height());
}

void EditorScrollView::setContentHeight(qreal h) {
    m_contentH = h;
    m_hover = -1;
    setOffset(m_offset);
    update();
}

void EditorScrollView::setOffset(qreal y) {
    const qreal next = std::clamp(y, 0.0, maxOffset());
    if (qFuzzyCompare(next + 1.0, m_offset + 1.0))
        return;
    m_offset = next;
    update();
    emit scrolled(m_offset);
}

void EditorScrollView::scrollTo(qreal y, bool animate) {
    if (m_anim)
        m_anim->stop();
    const qreal target = std::clamp(y, 0.0, maxOffset());
    if (!animate || !isVisible()) {
        setOffset(target);
        return;
    }
    if (!m_anim) {
        m_anim = new QVariantAnimation(this);
        m_anim->setEasingCurve(tokens::motion::easeOut());
        connect(m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            setOffset(v.toReal());
        });
    }
    m_anim->setDuration(tokens::motion::Slide);
    m_anim->setStartValue(m_offset);
    m_anim->setEndValue(target);
    m_anim->start();
}

void EditorScrollView::paintEvent(QPaintEvent* e) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    // El contenido no se sale de las esquinas redondeadas del panel.
    if (const auto* card = qobject_cast<const EditorGlassCard*>(parentWidget())) {
        QPainterPath clip;
        clip.addRoundedRect(QRectF(-x() + 1.0, -y() + 1.0, card->width() - 2.0, card->height() - 2.0),
                            card->cornerRadius() - 1.0, card->cornerRadius() - 1.0);
        p.setClipPath(clip);
    }
    p.save();
    p.translate(0.0, -m_offset);
    paintContent(p, QRectF(e->rect()).translated(0.0, m_offset));
    p.restore();
    if (m_showBar && maxOffset() > 1.0) {
        const qreal h = std::max(28.0, height() * height() / m_contentH);
        const qreal y = 2.0 + (height() - h - 4.0) * m_offset / maxOffset();
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.fill2);
        p.drawRoundedRect(QRectF(width() - 6.0, y, 3.0, h), 1.5, 1.5);
    }
}

void EditorScrollView::resizeEvent(QResizeEvent*) {
    setOffset(m_offset);
}

void EditorScrollView::wheelEvent(QWheelEvent* e) {
    e->accept();
    if (!e->pixelDelta().isNull()) {
        if (m_anim)
            m_anim->stop();
        setOffset(m_offset - wheelScroll(*e).y());
        return;
    }
    const bool running = m_anim && m_anim->state() == QAbstractAnimation::Running;
    const qreal from = running ? m_anim->endValue().toReal() : m_offset;
    scrollTo(from - wheelScroll(*e).y(), true);
}

void EditorScrollView::mousePressEvent(QMouseEvent* e) {
    if (m_anim)
        m_anim->stop();
    m_pressed = e->button() == Qt::LeftButton;
    m_dragging = false;
    m_pressY = m_lastY = e->position().y();
    m_pressOffset = m_offset;
    m_velocity = 0.0;
    m_lastMs = QDateTime::currentMSecsSinceEpoch();
    e->accept();
}

void EditorScrollView::mouseMoveEvent(QMouseEvent* e) {
    const qreal y = e->position().y();
    if (m_pressed && (e->buttons() & Qt::LeftButton)) {
        if (!m_dragging && std::abs(y - m_pressY) > 8.0 && maxOffset() > 0.0) {
            m_dragging = true;
            m_pressY = y;
            m_hover = -1;
        }
        if (m_dragging) {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const qreal v = (m_lastY - y) / std::max<qint64>(1, now - m_lastMs);
            m_velocity = m_velocity * 0.6 + v * 0.4;
            m_lastMs = now;
            m_lastY = y;
            setOffset(m_pressOffset + m_pressY - y);
        }
        return;
    }
    const int h = itemAt(QPointF(e->position().x(), y + m_offset));
    if (h != m_hover) {
        m_hover = h;
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorScrollView::mouseReleaseEvent(QMouseEvent* e) {
    const bool dragged = m_dragging;
    m_dragging = m_pressed = false;
    if (dragged) {
        const bool still = QDateTime::currentMSecsSinceEpoch() - m_lastMs > 80;
        if (!still && std::abs(m_velocity) > 0.15)
            scrollTo(m_offset + std::clamp(m_velocity, -4.0, 4.0) * 220.0, true);
        return;
    }
    if (!rect().contains(e->position().toPoint()))
        return;
    const int i = itemAt(QPointF(e->position().x(), e->position().y() + m_offset));
    if (i < 0)
        return;
    if (e->button() == Qt::LeftButton)
        itemTapped(i);
    else if (e->button() == Qt::RightButton)
        itemMenu(i);
}

void EditorScrollView::leaveEvent(QEvent*) {
    if (m_hover != -1) {
        m_hover = -1;
        update();
    }
}

void EditorScrollView::cancelScrollDrag() {
    m_pressed = false;
    m_dragging = false;
    m_velocity = 0.0;
}

void EditorScrollView::tabletEvent(QTabletEvent* e) {
    e->ignore();
}

} // namespace finily
