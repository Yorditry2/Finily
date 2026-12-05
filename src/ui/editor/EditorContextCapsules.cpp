#include "ui/editor/EditorContextCapsules.h"

#include "core/FontCatalog.h"
#include "core/ShapeProtocols.h"
#include "engine/MathRenderEngine.h"
#include "engine/SpellChecker.h"
#include "engine/StickerLibrary.h"
#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"

#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStringList>
#include <QTabletEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {

// Campo compacto editable de tamaño de letra (clic o doble clic para escribir un valor exacto).
class CapsuleFontSizeField : public QWidget {
public:
    CapsuleFontSizeField(int value, int minVal, int maxVal, bool dark, QWidget* parent = nullptr)
        : QWidget(parent),
          m_value(std::clamp(value, minVal, maxVal)),
          m_minVal(minVal),
          m_maxVal(maxVal),
          m_dark(dark),
          m_pal(editorPaletteFor(dark)) {
        setFixedSize(36, 30);
        setCursor(Qt::IBeamCursor);
        setFocusPolicy(Qt::NoFocus);
        setToolTip(QStringLiteral("Clic o doble clic para escribir el tamaño"));

        m_edit = new QLineEdit(this);
        m_edit->setGeometry(0, 2, 36, 26);
        m_edit->setAlignment(Qt::AlignCenter);
        m_edit->setFont(editorTabularFont(13.0, QFont::DemiBold));
        m_edit->setValidator(new QIntValidator(m_minVal, m_maxVal, m_edit));
        m_edit->setFrame(false);
        m_edit->setStyleSheet(QStringLiteral(
            "QLineEdit { background: %1; color: %2; border: 1.5px solid %3; "
            "border-radius: 7px; padding: 0 2px; selection-background-color: %3; }")
            .arg(m_dark ? QStringLiteral("rgba(255,255,255,0.08)") : QStringLiteral("rgba(15,23,42,0.06)"),
                 m_pal.text.name(),
                 m_pal.accent.name()));
        m_edit->hide();
        m_edit->installEventFilter(this);

        QObject::connect(m_edit, &QLineEdit::returnPressed, this, [this] { commitEdit(true); });
        QObject::connect(m_edit, &QLineEdit::editingFinished, this, [this] {
            if (m_editing)
                commitEdit(true);
        });
    }

    std::function<void(int)> onCommitted;

protected:
    void paintEvent(QPaintEvent*) override {
        if (m_editing)
            return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (m_hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(255, 255, 255, 16) : m_pal.hover);
            p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 2.0, -0.5, -2.0), 7.0, 7.0);
        }
        p.setFont(editorTabularFont(13.0, QFont::DemiBold));
        p.setPen(m_pal.text);
        p.drawText(rect(), Qt::AlignCenter, QString::number(m_value));
    }

    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) {
            beginEdit();
            e->accept();
        }
    }

    void mouseDoubleClickEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) {
            beginEdit();
            e->accept();
        }
    }

    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == m_edit && event->type() == QEvent::KeyPress) {
            auto* ke = static_cast<QKeyEvent*>(event);
            if (ke->key() == Qt::Key_Escape) {
                commitEdit(false);
                return true;
            }
        }
        return QWidget::eventFilter(watched, event);
    }

private:
    void beginEdit() {
        if (m_editing)
            return;
        m_editing = true;
        m_edit->setText(QString::number(m_value));
        m_edit->show();
        m_edit->setFocus(Qt::MouseFocusReason);
        m_edit->selectAll();
        update();
    }

    void commitEdit(bool accept) {
        if (!m_editing)
            return;
        m_editing = false;
        const QString raw = m_edit->text().trimmed();
        m_edit->hide();
        bool ok = false;
        const int parsed = raw.toInt(&ok);
        auto cb = onCommitted;
        if (accept && ok) {
            const int clamped = std::clamp(parsed, m_minVal, m_maxVal);
            m_value = clamped;
            update();
            if (cb)
                cb(clamped);
            return;
        }
        update();
    }

    int m_value = 24;
    int m_minVal = 10;
    int m_maxVal = 180;
    bool m_dark = false;
    EditorPalette m_pal;
    bool m_hovered = false;
    bool m_editing = false;
    QLineEdit* m_edit = nullptr;
};

// Botón 34x34 con icono de Pausa / Reanudar pintado con QPainter para stickers animados.
class CapsulePlayPauseBtn : public QWidget {
public:
    CapsulePlayPauseBtn(bool paused, bool dark, QWidget* parent = nullptr)
        : QWidget(parent), m_paused(paused), m_dark(dark), m_pal(editorPaletteFor(dark)) {
        setFixedSize(34, 34);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setToolTip(paused ? QStringLiteral("Reanudar animación") : QStringLiteral("Pausar animación"));
    }
    std::function<void()> onClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (m_paused) {
            QColor bg = m_pal.accent;
            bg.setAlphaF(0.16);
            p.setPen(QPen(m_pal.accent, 1.4));
            p.setBrush(bg);
            p.drawRoundedRect(QRectF(rect()).adjusted(0.7, 0.7, -0.7, -0.7), 10.0, 10.0);
        } else if (m_hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(255, 255, 255, 16) : m_pal.hover);
            p.drawRoundedRect(rect(), 10.0, 10.0);
        }
        const QColor fg = m_paused ? m_pal.accent : m_pal.text;
        p.setPen(Qt::NoPen);
        p.setBrush(fg);
        if (m_paused) {
            QPolygonF tri;
            tri << QPointF(13.0, 10.5) << QPointF(23.5, 17.0) << QPointF(13.0, 23.5);
            p.drawPolygon(tri);
        } else {
            p.drawRoundedRect(QRectF(12.0, 11.0, 3.6, 12.0), 1.5, 1.5);
            p.drawRoundedRect(QRectF(18.4, 11.0, 3.6, 12.0), 1.5, 1.5);
        }
    }
    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClicked)
            onClicked();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    bool m_paused = false;
    bool m_dark = false;
    EditorPalette m_pal;
    bool m_hovered = false;
};

// Botón cuadrado de relleno 34x34 para Rectángulo de Figuras (muestra color/opacidad o barra roja si sin relleno).
class CapsuleRectFillBtn : public QWidget {
public:
    CapsuleRectFillBtn(const QColor& fillCol, double opacity, bool active, bool dark, QWidget* parent = nullptr)
        : QWidget(parent),
          m_fill(fillCol),
          m_opacity(std::clamp(opacity, 0.08, 1.0)),
          m_active(active),
          m_dark(dark),
          m_pal(editorPaletteFor(dark)) {
        setFixedSize(34, 34);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setToolTip(QStringLiteral("Relleno y transparencia"));
    }
    void setFill(const QColor& col, double op) {
        const double cOp = std::clamp(op, 0.08, 1.0);
        if (m_fill == col && std::abs(m_opacity - cOp) < 1e-4)
            return;
        m_fill = col;
        m_opacity = cOp;
        update();
    }
    void setActive(bool on) {
        if (m_active == on)
            return;
        m_active = on;
        update();
    }
    std::function<void()> onClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (m_active) {
            QColor bg = m_pal.accent;
            bg.setAlphaF(0.16);
            p.setPen(QPen(m_pal.accent, 1.4));
            p.setBrush(bg);
            p.drawRoundedRect(QRectF(rect()).adjusted(0.7, 0.7, -0.7, -0.7), 10.0, 10.0);
        } else if (m_hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(255, 255, 255, 16) : m_pal.hover);
            p.drawRoundedRect(rect(), 10.0, 10.0);
        }
        const QRectF sq(7.0, 7.0, 20.0, 20.0);
        if (m_fill.isValid()) {
            QColor vis = m_fill;
            vis.setAlphaF(std::max(0.32, m_opacity));
            p.setPen(QPen(m_fill, 1.6));
            p.setBrush(vis);
            p.drawRoundedRect(sq, 5.5, 5.5);
        } else {
            p.setPen(QPen(m_dark ? QColor(255, 255, 255, 95) : QColor(15, 23, 42, 95), 1.5));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(sq, 5.5, 5.5);
            p.setPen(QPen(QColor("#F87171"), 1.8, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(sq.left() + 3.5, sq.bottom() - 3.5),
                       QPointF(sq.right() - 3.5, sq.top() + 3.5));
        }
    }
    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClicked)
            onClicked();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    QColor m_fill;
    double m_opacity = 0.22;
    bool m_active = false;
    bool m_dark = false;
    EditorPalette m_pal;
    bool m_hovered = false;
};

// Botón circular de color 34x34 con círculo de 20 px + doble anillo (DESIGN §7.5.2).
class CapsuleColorSwatchBtn : public QWidget {
public:
    CapsuleColorSwatchBtn(const QColor& col, bool dark, QWidget* parent = nullptr)
        : QWidget(parent), m_color(col), m_dark(dark), m_pal(editorPaletteFor(dark)) {
        setFixedSize(34, 34);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setToolTip(QStringLiteral("Color"));
    }
    void setColor(const QColor& col) {
        if (m_color == col)
            return;
        m_color = col;
        update();
    }
    std::function<void()> onClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (m_hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(255, 255, 255, 15) : m_pal.hover);
            p.drawRoundedRect(rect(), 10.0, 10.0);
        }
        const QPointF c = QRectF(rect()).center();
        const qreal r = 10.0; // diámetro 20 px
        p.setPen(QPen(m_dark ? QColor(255, 255, 255, 89) : QColor(15, 23, 42, 70), 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c, r + 2.5, r + 2.5);
        p.setPen(QPen(m_pal.surfaceSolid, 2.0));
        p.setBrush(m_color.isValid() ? m_color : m_pal.text);
        p.drawEllipse(c, r, r);
    }
    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClicked)
            onClicked();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    QColor m_color;
    bool m_dark = false;
    EditorPalette m_pal;
    bool m_hovered = false;
};

// Ficha de variante en el piso superior (alto 34, padding 7 izq / 10 der, glifo 20 px + nombre 12.5 px).
class CapsuleVariantChip : public QWidget {
public:
    CapsuleVariantChip(const QString& label, bool active, bool dark,
                       std::function<void(QPainter&, const QRectF&, const QColor&)> glyphPainter,
                       QWidget* parent = nullptr)
        : QWidget(parent),
          m_label(label),
          m_active(active),
          m_dark(dark),
          m_pal(editorPaletteFor(dark)),
          m_paintGlyph(std::move(glyphPainter)) {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        if (label.isEmpty()) {
            setFixedSize(40, 34); // ficha solo icono
            return;
        }
        const QFontMetricsF fm(editorFont(12.5, active ? QFont::DemiBold : QFont::Medium));
        if (m_paintGlyph) {
            const int w = int(std::ceil(7.0 + 20.0 + 6.0 + fm.horizontalAdvance(label) + 10.0));
            setFixedSize(std::max(54, w), 34);
        } else {
            const int w = int(std::ceil(10.0 + fm.horizontalAdvance(label) + 10.0));
            setFixedSize(std::clamp(w, 44, 210), 34);
        }
    }
    std::function<void()> onClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r(rect());
        if (m_active) {
            QColor bg = m_pal.accent;
            bg.setAlphaF(0.16);
            p.setPen(QPen(m_pal.accent, 1.5));
            p.setBrush(bg);
            p.drawRoundedRect(r.adjusted(0.75, 0.75, -0.75, -0.75), 10.0, 10.0);
        } else if (m_hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(255, 255, 255, 15) : m_pal.hover);
            p.drawRoundedRect(r, 10.0, 10.0);
        }

        const QColor fg = (m_active || m_hovered) ? m_pal.text : (m_dark ? QColor("#A1A1AA") : m_pal.muted);
        if (!m_paintGlyph) {
            p.setFont(editorFont(12.5, m_active ? QFont::DemiBold : QFont::Medium));
            p.setPen(fg);
            const QRectF inner = r.adjusted(9.0, 0.0, -9.0, 0.0);
            const QString elided = QFontMetricsF(p.font()).elidedText(
                m_label, Qt::ElideRight, std::max(10, int(std::floor(inner.width()))));
            p.drawText(inner, Qt::AlignCenter, elided);
            return;
        }
        const qreal gs = m_label.isEmpty() ? 24.0 : 20.0;
        const qreal glyphX = m_label.isEmpty() ? (width() - gs) * 0.5 : 7.0;
        const QRectF glyphR(glyphX, (height() - gs) * 0.5, gs, gs);
        m_paintGlyph(p, glyphR, fg);
        if (m_label.isEmpty())
            return;

        p.setFont(editorFont(12.5, m_active ? QFont::DemiBold : QFont::Medium));
        p.setPen(fg);
        p.drawText(QRectF(glyphR.right() + 6.0, 0.0, width() - glyphR.right() - 14.0, height()),
                   Qt::AlignLeft | Qt::AlignVCenter, m_label);
    }
    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClicked)
            onClicked();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    QString m_label;
    bool m_active = false;
    bool m_dark = false;
    EditorPalette m_pal;
    std::function<void(QPainter&, const QRectF&, const QColor&)> m_paintGlyph;
    bool m_hovered = false;
};

// Chip vectorial de alternativa LaTeX en el piso superior (alto 30 px, render real con MicroTeX).
class CapsuleLatexAltChip : public QWidget {
public:
    CapsuleLatexAltChip(const QString& latex, bool active, bool dark, QWidget* parent = nullptr)
        : QWidget(parent),
          m_latex(latex),
          m_active(active),
          m_dark(dark),
          m_pal(editorPaletteFor(dark)) {
        setCursor(active ? Qt::ArrowCursor : Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setToolTip(active ? QStringLiteral("Fórmula actual: %1").arg(latex)
                          : QStringLiteral("Aplicar: %1").arg(latex));

        m_measuredSize = measureLatexFormula(m_latex, kBaseFontPx, false);
        if (m_measuredSize.isValid() && m_measuredSize.width() > 0.0 && m_measuredSize.height() > 0.0) {
            const double maxInnerW = kMaxWidth - 2.0 * kPadX;
            const double maxInnerH = kChipHeight - 2.0 * kPadY;
            const double scaleH = (m_measuredSize.height() > maxInnerH)
                ? (maxInnerH / m_measuredSize.height()) : 1.0;
            const double scaleW = (m_measuredSize.width() * scaleH > maxInnerW)
                ? (maxInnerW / m_measuredSize.width()) : scaleH;
            m_scale = std::clamp(std::min(scaleH, scaleW), 0.25, 1.0);
            const double contentW = m_measuredSize.width() * m_scale;
            const int chipW = int(std::ceil(std::clamp(contentW + 2.0 * kPadX, kMinWidth, kMaxWidth)));
            setFixedSize(chipW, int(kChipHeight));
        } else {
            m_useFallbackText = true;
            const QFontMetricsF fm(editorFont(12.0, active ? QFont::DemiBold : QFont::Medium));
            const int chipW = int(std::ceil(
                std::clamp(fm.horizontalAdvance(m_latex) + 2.0 * kPadX, kMinWidth, kMaxWidth)));
            setFixedSize(chipW, int(kChipHeight));
        }
    }
    std::function<void()> onClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r(rect());
        if (m_active) {
            QColor bg = m_pal.accent;
            bg.setAlphaF(0.18);
            p.setPen(QPen(m_pal.accent, 1.5));
            p.setBrush(bg);
            p.drawRoundedRect(r.adjusted(0.75, 0.75, -0.75, -0.75), 9.5, 9.5);
        } else if (m_hovered) {
            p.setPen(QPen(m_dark ? QColor(255, 255, 255, 34) : QColor(15, 23, 42, 26), 1.0));
            p.setBrush(m_dark ? QColor(255, 255, 255, 20) : m_pal.hover);
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 9.5, 9.5);
        } else {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(255, 255, 255, 9) : QColor(15, 23, 42, 8));
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 9.5, 9.5);
        }

        QColor fg = m_pal.text;
        if (!m_active && !m_hovered)
            fg.setAlpha(238);

        const QRectF inner = r.adjusted(kPadX, kPadY, -kPadX, -kPadY);
        if (!m_useFallbackText && m_measuredSize.isValid() && m_measuredSize.width() > 0.0
            && m_measuredSize.height() > 0.0) {
            const qreal drawW = m_measuredSize.width() * m_scale;
            const qreal drawH = m_measuredSize.height() * m_scale;
            const qreal ox = inner.left() + (inner.width() - drawW) * 0.5;
            const qreal oy = inner.top() + (inner.height() - drawH) * 0.5;
            p.save();
            p.setClipRect(r.adjusted(2.0, 1.0, -2.0, -1.0));
            p.translate(ox, oy);
            p.scale(m_scale, m_scale);
            const bool drawn = drawLatexFormula(p, QPointF(0.0, 0.0), m_latex, kBaseFontPx, fg, false);
            p.restore();
            if (drawn)
                return;
        }

        p.setFont(editorFont(12.0, m_active ? QFont::DemiBold : QFont::Medium));
        p.setPen(fg);
        const QString elided = QFontMetricsF(p.font()).elidedText(
            m_latex, Qt::ElideRight, std::max(10, int(std::floor(inner.width()))));
        p.drawText(inner, Qt::AlignCenter, elided);
    }
    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClicked)
            onClicked();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    static constexpr double kChipHeight = 34.0;
    static constexpr double kPadX = 11.0;
    static constexpr double kPadY = 4.0;
    static constexpr double kMinWidth = 46.0;
    static constexpr double kMaxWidth = 168.0;
    static constexpr double kBaseFontPx = 17.5;

    QString m_latex;
    bool m_active = false;
    bool m_dark = false;
    EditorPalette m_pal;
    QSizeF m_measuredSize;
    double m_scale = 1.0;
    bool m_useFallbackText = false;
    bool m_hovered = false;
};

// Segmentado oscuro de estilo de trazo (Sólida / Guiones / Puntos), DESIGN §7.5.2.
class CapsuleStyleSeg : public QWidget {
public:
    CapsuleStyleSeg(LinePattern activePat, bool disabledForDim, bool dark, QWidget* parent = nullptr)
        : QWidget(parent),
          m_activePat(activePat),
          m_disabled(disabledForDim),
          m_dark(dark),
          m_pal(editorPaletteFor(dark)) {
        setFixedSize(2 + 32 * 3 + 2, 34);
        setMouseTracking(true);
        setCursor(disabledForDim ? Qt::ArrowCursor : Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        if (disabledForDim)
            setToolTip(QStringLiteral("La cota siempre es sólida"));
    }
    std::function<void(LinePattern)> onPicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (m_disabled)
            p.setOpacity(0.35);

        p.setPen(Qt::NoPen);
        p.setBrush(m_dark ? QColor("#12141A") : m_pal.subtle);
        p.drawRoundedRect(rect(), 11.0, 11.0);

        const LinePattern pats[3] = {LinePattern::Solid, LinePattern::Dashed, LinePattern::Dotted};
        const char* icons[3] = {"line-solid", "line-dashed", "line-dotted"};
        for (int i = 0; i < 3; ++i) {
            const QRectF r(2.0 + i * 32.0, 2.0, 32.0, 30.0);
            const bool on = (!m_disabled && m_activePat == pats[i]) || (m_disabled && i == 0);
            if (on) {
                p.setBrush(m_dark ? QColor("#2E323D") : m_pal.surfaceSolid);
                p.drawRoundedRect(r, 9.0, 9.0);
            } else if (!m_disabled && i == m_hover) {
                p.setBrush(m_dark ? QColor(255, 255, 255, 14) : m_pal.hover);
                p.drawRoundedRect(r, 9.0, 9.0);
            }
            const QColor fg = on ? m_pal.text : (m_dark ? QColor("#A1A1AA") : m_pal.muted);
            paintUiIcon(&p, QRectF(r.center().x() - 9.0, r.center().y() - 9.0, 18.0, 18.0),
                        QString::fromLatin1(icons[i]), fg, QStringLiteral("editor"));
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (m_disabled) return;
        const int idx = std::clamp(int((e->position().x() - 2.0) / 32.0), 0, 2);
        if (idx != m_hover) {
            m_hover = idx;
            static const char* kTips[3] = {"Sólida", "Guiones", "Puntos"};
            setToolTip(QString::fromUtf8(kTips[idx]));
            update();
        }
    }
    void leaveEvent(QEvent*) override { m_hover = -1; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (m_disabled || e->button() != Qt::LeftButton) return;
        const int idx = std::clamp(int((e->position().x() - 2.0) / 32.0), 0, 2);
        const LinePattern pats[3] = {LinePattern::Solid, LinePattern::Dashed, LinePattern::Dotted};
        if (onPicked) onPicked(pats[idx]);
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    LinePattern m_activePat;
    bool m_disabled = false;
    bool m_dark = false;
    EditorPalette m_pal;
    int m_hover = -1;
};

// Icono dinámico de porción de pizza (20x20 px) que refleja el ángulo actual.
class CapsulePizzaIcon : public QWidget {
public:
    CapsulePizzaIcon(double deg, bool dark, QWidget* parent = nullptr)
        : QWidget(parent), m_deg(deg), m_pal(editorPaletteFor(dark)) {
        setFixedSize(24, 34);
    }
    void setDegrees(double deg) { m_deg = deg; update(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF c(2.0, (height() - 20.0) * 0.5, 20.0, 20.0);
        p.setPen(QPen(m_pal.muted, 1.3));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c.adjusted(1.5, 1.5, -1.5, -1.5));

        QColor fill = m_pal.accent;
        fill.setAlphaF(0.30);
        p.setPen(QPen(m_pal.accent, 1.6));
        p.setBrush(fill);
        if (m_deg >= 359.0) {
            p.drawEllipse(c.adjusted(1.5, 1.5, -1.5, -1.5));
        } else {
            p.drawPie(c.adjusted(1.5, 1.5, -1.5, -1.5), 90 * 16, -int(std::round(m_deg * 16.0)));
        }
    }

private:
    double m_deg = 360.0;
    EditorPalette m_pal;
};

QFont textFamilyPreviewFont(int idx, qreal px) {
    return makeCatalogFont(idx, px, false, false);
}

QString textFamilyLabel(int idx) {
    return QString::fromLatin1(bundledFontAt(idx).displayName);
}

// Botón «Fuente ▾» de T1 (nombre escrito en su propia fuente).
class CapsuleFontButton : public QWidget {
public:
    CapsuleFontButton(int famIdx, bool active, bool dark, QWidget* parent = nullptr)
        : QWidget(parent),
          m_famIdx(famIdx),
          m_active(active),
          m_dark(dark),
          m_pal(editorPaletteFor(dark)) {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setToolTip(QStringLiteral("Fuente"));
        const QFont f = textFamilyPreviewFont(famIdx, 13.0);
        const int tw = int(std::ceil(QFontMetricsF(f).horizontalAdvance(textFamilyLabel(famIdx))));
        setFixedSize(std::max(72, tw + 30), 34);
    }
    std::function<void()> onClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r(rect());
        if (m_active) {
            QColor bg = m_pal.accent;
            bg.setAlphaF(0.16);
            p.setPen(QPen(m_pal.accent, 1.5));
            p.setBrush(bg);
            p.drawRoundedRect(r.adjusted(0.75, 0.75, -0.75, -0.75), 10.0, 10.0);
        } else if (m_hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(255, 255, 255, 15) : m_pal.hover);
            p.drawRoundedRect(r, 10.0, 10.0);
        }

        const QColor fg = (m_active || m_hovered) ? m_pal.text : (m_dark ? QColor("#D4D4D8") : m_pal.text);
        p.setFont(textFamilyPreviewFont(m_famIdx, 13.0));
        p.setPen(fg);
        p.drawText(QRectF(10.0, 0.0, width() - 24.0, height()),
                   Qt::AlignLeft | Qt::AlignVCenter, textFamilyLabel(m_famIdx));

        QColor chevCol = fg;
        chevCol.setAlphaF(0.60);
        p.setFont(editorFont(10.0, QFont::Medium));
        p.setPen(chevCol);
        p.drawText(QRectF(width() - 18.0, 0.0, 12.0, height()),
                   Qt::AlignCenter, QStringLiteral("▾"));
    }
    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClicked)
            onClicked();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    int m_famIdx = 0;
    bool m_active = false;
    bool m_dark = false;
    EditorPalette m_pal;
    bool m_hovered = false;
};

// Botón −/+ con repetición automática cada 80 ms tras 400 ms al mantener pulsado (DESIGN §7.7).
class CapsuleRepeatIconBtn : public QWidget {
public:
    CapsuleRepeatIconBtn(const QString& icon, bool dark, QWidget* parent = nullptr)
        : QWidget(parent), m_icon(icon), m_dark(dark), m_pal(editorPaletteFor(dark)) {
        setFixedSize(34, 34);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        m_delayTimer = new QTimer(this);
        m_delayTimer->setSingleShot(true);
        m_delayTimer->setInterval(400);
        m_repeatTimer = new QTimer(this);
        m_repeatTimer->setInterval(80);
        QObject::connect(m_delayTimer, &QTimer::timeout, this, [this] {
            if (m_pressed) {
                if (onStep) onStep();
                m_repeatTimer->start();
            }
        });
        QObject::connect(m_repeatTimer, &QTimer::timeout, this, [this] {
            if (m_pressed && onStep) onStep();
        });
    }
    std::function<void()> onStep;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (m_hovered || m_pressed) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(255, 255, 255, m_pressed ? 24 : 15) : m_pal.hover);
            p.drawRoundedRect(rect(), 10.0, 10.0);
        }
        paintUiIcon(&p, QRectF(8.0, 8.0, 18.0, 18.0), m_icon,
                    m_hovered ? m_pal.text : (m_dark ? QColor("#B4B6BF") : m_pal.icon),
                    QStringLiteral("ui"));
    }
    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override {
        m_hovered = false;
        m_pressed = false;
        m_delayTimer->stop();
        m_repeatTimer->stop();
        update();
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) {
            m_pressed = true;
            if (onStep) onStep();
            m_delayTimer->start();
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) {
            m_pressed = false;
            m_delayTimer->stop();
            m_repeatTimer->stop();
            update();
        }
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    QString m_icon;
    bool m_dark = false;
    EditorPalette m_pal;
    bool m_hovered = false;
    bool m_pressed = false;
    QTimer* m_delayTimer = nullptr;
    QTimer* m_repeatTimer = nullptr;
};

// Botón-interruptor B/I de T1 con estilo activo de §7.5 (acento 16% + borde 1.5 px).
class CapsuleToggleIconBtn : public QWidget {
public:
    CapsuleToggleIconBtn(const QString& icon, bool active, bool dark, const QString& tip, QWidget* parent = nullptr)
        : QWidget(parent), m_icon(icon), m_active(active), m_dark(dark), m_pal(editorPaletteFor(dark)) {
        setFixedSize(34, 34);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setToolTip(tip);
    }
    std::function<void()> onClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r(rect());
        if (m_active) {
            QColor bg = m_pal.accent;
            bg.setAlphaF(0.16);
            p.setPen(QPen(m_pal.accent, 1.5));
            p.setBrush(bg);
            p.drawRoundedRect(r.adjusted(0.75, 0.75, -0.75, -0.75), 10.0, 10.0);
        } else if (m_hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(255, 255, 255, 15) : m_pal.hover);
            p.drawRoundedRect(r, 10.0, 10.0);
        }
        const QColor fg = (m_active || m_hovered) ? m_pal.text : (m_dark ? QColor("#B4B6BF") : m_pal.icon);
        paintUiIcon(&p, QRectF(8.0, 8.0, 18.0, 18.0), m_icon, fg, QStringLiteral("editor"));
    }
    void enterEvent(QEnterEvent*) override { m_hovered = true; update(); }
    void leaveEvent(QEvent*) override { m_hovered = false; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && onClicked)
            onClicked();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    QString m_icon;
    bool m_active = false;
    bool m_dark = false;
    EditorPalette m_pal;
    bool m_hovered = false;
};

} // namespace

// ---------------- EditorFontPopover (T1) ----------------

EditorFontPopover::EditorFontPopover(QWidget* parent)
    : EditorGlassCard(parent) {
    setRole(Role::PopoverSolid);
    setCornerRadius(14.0);
    setFixedSize(252, 340); // 10 filas de 40 px con desplazamiento interno
    setMouseTracking(true);
    hide();

    m_openAnim = new QVariantAnimation(this);
    m_openAnim->setDuration(160);
    m_openAnim->setEasingCurve(editorEasingOut());
    connect(m_openAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        m_openT = v.toReal();
        setRevealProgress(m_openT);
        update();
    });

    m_scrollAnim = new QVariantAnimation(this);
    m_scrollAnim->setDuration(120);
    m_scrollAnim->setEasingCurve(editorEasingOut());
    connect(m_scrollAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        m_scrollOffset = v.toInt();
        update();
    });
}

void EditorFontPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
}

QRectF EditorFontPopover::rowRect(int idx) const {
    return QRectF(6.0, 6.0 + idx * 40.0 - m_scrollOffset, width() - 12.0, 40.0);
}

int EditorFontPopover::maxScrollOffset() const {
    return std::max(0, 6 + int(bundledFonts().size()) * 40 + 6 - (height() - 12));
}

void EditorFontPopover::openAbove(const QRect& anchorInParent, const QSize& bounds, int activeFamilyIdx) {
    m_activeIdx = std::clamp(activeFamilyIdx, 0, int(bundledFonts().size()) - 1);
    m_hoverIdx = -1;
    if (m_scrollAnim)
        m_scrollAnim->stop();
    m_scrollTarget = std::clamp(m_activeIdx * 40 - (height() - 52) / 2, 0, maxScrollOffset());
    m_scrollOffset = m_scrollTarget;
    const int margin = 10;
    const int x = std::clamp(anchorInParent.center().x() - width() / 2,
                             margin, std::max(margin, bounds.width() - width() - margin));
    const int y = std::clamp(anchorInParent.top() - height() - 8,
                             margin, std::max(margin, bounds.height() - height() - margin));
    move(x, y);
    show();
    raise();
    if (!tokens::reducedMotion()) {
        m_openAnim->stop();
        m_openT = 0.0;
        setRevealProgress(0.0);
        m_openAnim->setStartValue(0.0);
        m_openAnim->setEndValue(1.0);
        m_openAnim->start();
    } else {
        m_openT = 1.0;
        setRevealProgress(1.0);
    }
    emit visibilityChanged();
    update();
}

void EditorFontPopover::closePopover() {
    if (!isVisible())
        return;
    m_openAnim->stop();
    if (m_scrollAnim)
        m_scrollAnim->stop();
    m_hoverIdx = -1;
    hide();
    emit visibilityChanged();
}

void EditorFontPopover::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (m_openT < 0.999) {
        p.setOpacity(m_openT);
        p.translate(0.0, (1.0 - m_openT) * 6.0);
    }

    p.save();
    p.setClipRect(QRectF(6.0, 6.0, width() - 12.0, height() - 12.0));
    const auto& fonts = bundledFonts();
    for (int i = 0; i < fonts.size(); ++i) {
        const QRectF r = rowRect(i);
        if (!r.intersects(QRectF(6.0, 6.0, width() - 12.0, height() - 12.0)))
            continue;
        const bool active = (i == m_activeIdx);
        const bool hovered = (i == m_hoverIdx);
        if (active) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor("#2E323D") : m_pal.subtle);
            p.drawRoundedRect(r, 9.0, 9.0);
        } else if (hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(255, 255, 255, 15) : m_pal.hover);
            p.drawRoundedRect(r, 9.0, 9.0);
        }

        const qreal rightReserve = active ? 30.0 : 10.0;
        const QRectF categoryRect(r.right() - rightReserve - 66.0, r.top(), 66.0, r.height());
        const QRectF nameRect(r.left() + 10.0, r.top(),
                              categoryRect.left() - r.left() - 20.0, r.height());
        p.setFont(makeCatalogFont(fonts.at(i).index, 15.0, false, false));
        p.setPen(active ? m_pal.text : (m_dark ? QColor("#D4D4D8") : m_pal.text));
        const QString name = QString::fromLatin1(fonts.at(i).displayName);
        p.drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetricsF(p.font()).elidedText(name, Qt::ElideRight, int(nameRect.width())));

        p.setFont(editorFont(9.0, QFont::Medium));
        p.setPen(m_dark ? QColor(110, 113, 125) : QColor(150, 150, 158));
        const QString category = QString::fromLatin1(fonts.at(i).categoryName);
        p.drawText(categoryRect, Qt::AlignRight | Qt::AlignVCenter,
                   QFontMetricsF(p.font()).elidedText(category, Qt::ElideRight, int(categoryRect.width())));

        if (active) {
            p.setFont(editorFont(13.0, QFont::DemiBold));
            p.setPen(m_pal.accent);
            p.drawText(QRectF(r.right() - 26.0, r.top(), 18.0, r.height()),
                       Qt::AlignCenter, QStringLiteral("✓"));
        }
    }
    p.restore();
}

void EditorFontPopover::mouseMoveEvent(QMouseEvent* e) {
    int hit = -1;
    for (int i = 0; i < bundledFonts().size(); ++i) {
        if (rowRect(i).contains(e->position())) { hit = i; break; }
    }
    if (hit != m_hoverIdx) {
        m_hoverIdx = hit;
        setCursor(hit >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorFontPopover::leaveEvent(QEvent*) {
    if (m_hoverIdx != -1) {
        m_hoverIdx = -1;
        setCursor(Qt::ArrowCursor);
        update();
    }
}

void EditorFontPopover::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton)
        return;
    for (int i = 0; i < bundledFonts().size(); ++i) {
        if (rowRect(i).contains(e->position())) {
            closePopover();
            emit fontPicked(i);
            return;
        }
    }
}

void EditorFontPopover::wheelEvent(QWheelEvent* e) {
    const int next = std::clamp(m_scrollTarget + int(e->angleDelta().y() / 120) * 40,
                                0, maxScrollOffset());
    m_scrollTarget = next;
    if (tokens::reducedMotion() || !m_scrollAnim) {
        m_scrollOffset = next;
        update();
    } else {
        m_scrollAnim->stop();
        m_scrollAnim->setStartValue(m_scrollOffset);
        m_scrollAnim->setEndValue(next);
        m_scrollAnim->start();
    }
    e->accept();
}

// ---------------- EditorRectFillPopover ----------------

EditorRectFillPopover::EditorRectFillPopover(QWidget* parent)
    : EditorGlassCard(parent) {
    setRole(Role::PopoverSolid);
    setCornerRadius(14.0);
    setFixedSize(262, 92);
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    hide();
}

void EditorRectFillPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    update();
}

void EditorRectFillPopover::openAbove(const QRect& anchorInParent, const QSize& bounds,
                                      const QVector<QColor>& palette, const QColor& currentFill,
                                      const QColor& fallbackBorder, double currentOpacity) {
    m_palette = palette.mid(0, 5);
    m_fillColor = currentFill;
    m_fallbackBorder = fallbackBorder.isValid() ? fallbackBorder : QColor("#7DD3FC");
    m_opacity = std::clamp(currentOpacity, 0.08, 1.0);
    m_hoverSwatch = -1;
    m_draggingOp = false;

    const int margin = 10;
    const int x = std::clamp(anchorInParent.center().x() - width() / 2,
                             margin, std::max(margin, bounds.width() - width() - margin));
    const int y = std::clamp(anchorInParent.top() - height() - 10,
                             margin, std::max(margin, bounds.height() - height() - margin));
    move(x, y);
    show();
    raise();
    emit visibilityChanged();
    update();
}

void EditorRectFillPopover::closePopover() {
    if (!isVisible())
        return;
    m_hoverSwatch = -1;
    m_draggingOp = false;
    hide();
    emit visibilityChanged();
}

QRectF EditorRectFillPopover::swatchRect(int idx) const {
    const qreal startX = 76.0;
    return QRectF(startX + idx * 29.0, 14.0, 23.0, 23.0);
}

QRectF EditorRectFillPopover::sliderRect() const {
    return QRectF(76.0, 56.0, width() - 90.0, 16.0);
}

void EditorRectFillPopover::applySliderAt(qreal x, bool recordUndo) {
    const QRectF sr = sliderRect();
    const double t = std::clamp((x - sr.left()) / std::max(1.0, sr.width()), 0.0, 1.0);
    m_opacity = std::clamp(0.08 + t * 0.92, 0.08, 1.0);
    if (!m_fillColor.isValid())
        m_fillColor = m_fallbackBorder;
    emit fillChanged(m_fillColor, m_opacity, recordUndo);
    update();
}

void EditorRectFillPopover::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const EditorPalette pal = editorPaletteFor(m_dark);
    p.setFont(editorFont(11.5, QFont::Medium));
    p.setPen(pal.muted);
    p.drawText(QRectF(14.0, 14.0, 58.0, 23.0), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("Relleno"));
    p.drawText(QRectF(14.0, 54.0, 58.0, 20.0), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("Opacidad"));

    // 0 = Sin relleno
    const int totalSw = 1 + int(m_palette.size());
    for (int i = 0; i < totalSw; ++i) {
        const QRectF r = swatchRect(i);
        const bool isNone = (i == 0);
        const bool active = isNone ? !m_fillColor.isValid()
                                   : (m_fillColor.isValid() && m_fillColor == m_palette.at(i - 1));
        if (active) {
            p.setPen(QPen(pal.text, 1.8));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(r.adjusted(-2.5, -2.5, 2.5, 2.5));
        } else if (i == m_hoverSwatch) {
            p.setPen(QPen(m_dark ? QColor(255, 255, 255, 90) : QColor(15, 23, 42, 70), 1.2));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(r.adjusted(-2.0, -2.0, 2.0, 2.0));
        }
        if (isNone) {
            p.setPen(QPen(m_dark ? QColor(255, 255, 255, 80) : QColor(15, 23, 42, 80), 1.2));
            p.setBrush(m_dark ? QColor(255, 255, 255, 14) : QColor(15, 23, 42, 10));
            p.drawEllipse(r);
            p.setPen(QPen(QColor("#F87171"), 1.8, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(r.left() + 5.0, r.bottom() - 5.0),
                       QPointF(r.right() - 5.0, r.top() + 5.0));
        } else {
            p.setPen(QPen(m_dark ? QColor(255, 255, 255, 45) : QColor(15, 23, 42, 40), 1.0));
            p.setBrush(m_palette.at(i - 1));
            p.drawEllipse(r);
        }
    }

    // Riel de opacidad sobre damero
    const QRectF sr = sliderRect();
    const QRectF track(sr.left(), sr.center().y() - 6.0, sr.width(), 12.0);
    p.save();
    QPainterPath clip;
    clip.addRoundedRect(track, 6.0, 6.0);
    p.setClipPath(clip);
    const int sq = 6;
    for (int y = int(track.top()); y < int(track.bottom()) + sq; y += sq) {
        for (int x = int(track.left()); x < int(track.right()) + sq; x += sq) {
            const bool odd = (((x - int(track.left())) / sq) + ((y - int(track.top())) / sq)) & 1;
            p.fillRect(QRectF(x, y, sq, sq),
                       odd ? (m_dark ? QColor(255, 255, 255, 36) : QColor(15, 23, 42, 26))
                           : (m_dark ? QColor(255, 255, 255, 12) : QColor(15, 23, 42, 8)));
        }
    }
    const QColor baseCol = m_fillColor.isValid() ? m_fillColor : m_fallbackBorder;
    QColor c0 = baseCol; c0.setAlphaF(0.08);
    QColor c1 = baseCol; c1.setAlphaF(1.0);
    QLinearGradient grad(track.left(), 0, track.right(), 0);
    grad.setColorAt(0.0, c0);
    grad.setColorAt(1.0, c1);
    p.fillRect(track, grad);
    p.restore();

    p.setPen(QPen(m_dark ? QColor(255, 255, 255, 34) : QColor(15, 23, 42, 30), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(track, 6.0, 6.0);

    const double t = std::clamp((m_opacity - 0.08) / 0.92, 0.0, 1.0);
    const QPointF thumbCenter(track.left() + t * track.width(), track.center().y());
    p.setPen(QPen(Qt::white, 2.0));
    p.setBrush(m_fillColor.isValid() ? m_fillColor : pal.muted);
    p.drawEllipse(thumbCenter, 7.0, 7.0);
}

void EditorRectFillPopover::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton)
        return;
    const QPointF pt = e->position();
    if (sliderRect().adjusted(-6, -6, 6, 6).contains(pt)) {
        m_draggingOp = true;
        applySliderAt(pt.x(), false);
        e->accept();
        return;
    }
    const int totalSw = 1 + int(m_palette.size());
    for (int i = 0; i < totalSw; ++i) {
        if (swatchRect(i).adjusted(-3, -3, 3, 3).contains(pt)) {
            m_fillColor = (i == 0) ? QColor() : m_palette.at(i - 1);
            emit fillChanged(m_fillColor, m_opacity, true);
            update();
            e->accept();
            return;
        }
    }
}

void EditorRectFillPopover::mouseMoveEvent(QMouseEvent* e) {
    const QPointF pt = e->position();
    if (m_draggingOp) {
        applySliderAt(pt.x(), false);
        e->accept();
        return;
    }
    int hit = -1;
    const int totalSw = 1 + int(m_palette.size());
    for (int i = 0; i < totalSw; ++i) {
        if (swatchRect(i).adjusted(-3, -3, 3, 3).contains(pt)) {
            hit = i;
            break;
        }
    }
    const bool overSlider = sliderRect().adjusted(-6, -6, 6, 6).contains(pt);
    if (hit != m_hoverSwatch) {
        m_hoverSwatch = hit;
        update();
    }
    setCursor((hit >= 0 || overSlider) ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

void EditorRectFillPopover::mouseReleaseEvent(QMouseEvent* e) {
    if (m_draggingOp && e->button() == Qt::LeftButton) {
        m_draggingOp = false;
        applySliderAt(e->position().x(), true);
        e->accept();
    }
}

void EditorRectFillPopover::leaveEvent(QEvent*) {
    if (m_hoverSwatch != -1) {
        m_hoverSwatch = -1;
        update();
    }
}

// ---------------- EditorSelectionMoreMenu (P1) ----------------

EditorSelectionMoreMenu::EditorSelectionMoreMenu(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas) {
    setRole(Role::PopoverSolid);
    setCornerRadius(14.0);
    setFixedSize(220, 232);
    setMouseTracking(true);
    hide();

    m_openAnim = new QVariantAnimation(this);
    m_openAnim->setDuration(160);
    m_openAnim->setEasingCurve(editorEasingOut());
    connect(m_openAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        m_openT = v.toReal();
        setRevealProgress(m_openT);
        update();
    });
}

void EditorSelectionMoreMenu::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
}

int EditorSelectionMoreMenu::menuHeight() const {
    int rows = 0;
    if (m_canvas && (m_canvas->canGroupSelection() || m_canvas->canUngroupSelection()))
        ++rows;
    if (m_canvas && m_canvas->hasLockableSelection())
        ++rows;
    if (m_canvas && m_canvas->isPresentationDocument())
        ++rows;
    return 164 + rows * 34;
}

QVector<EditorSelectionMoreMenu::Zone> EditorSelectionMoreMenu::zones() const {
    const qreal qaW = (width() - 20.0) * 0.5;
    QVector<Zone> result = {
        {HitId::Cut, QRectF(8.0, 8.0, qaW, 50.0), QStringLiteral("Cortar (Ctrl+X)")},
        {HitId::Copy, QRectF(12.0 + qaW, 8.0, qaW, 50.0), QStringLiteral("Copiar (Ctrl+C)")},
        {HitId::FlipH, QRectF(width() - 80.0, 74.0, 34.0, 30.0), QStringLiteral("Horizontal")},
        {HitId::FlipV, QRectF(width() - 42.0, 74.0, 34.0, 30.0), QStringLiteral("Vertical")},
        {HitId::Front, QRectF(width() - 80.0, 112.0, 34.0, 30.0), QStringLiteral("Traer al frente")},
        {HitId::Back, QRectF(width() - 42.0, 112.0, 34.0, 30.0), QStringLiteral("Enviar al fondo")},
    };
    qreal y = 156.0;
    if (m_canvas && (m_canvas->canGroupSelection() || m_canvas->canUngroupSelection())) {
        result.append({HitId::Group, QRectF(6.0, y, width() - 12.0, 34.0), {}});
        y += 34.0;
    }
    if (m_canvas && m_canvas->hasLockableSelection()) {
        result.append({HitId::Lock, QRectF(6.0, y, width() - 12.0, 34.0), {}});
        y += 34.0;
    }
    if (m_canvas && m_canvas->isPresentationDocument()) {
        result.append({HitId::Base, QRectF(6.0, y, width() - 12.0, 34.0),
                       QStringLiteral("Fijar como base de diapo")});
    }
    return result;
}

bool EditorSelectionMoreMenu::actionEnabled(HitId id) const {
    if (!m_canvas)
        return false;
    switch (id) {
    case HitId::Cut: case HitId::Copy: case HitId::Front: case HitId::Back:
        return m_canvas->hasSelection();
    case HitId::FlipH: case HitId::FlipV:
        return m_canvas->hasSelectedShape() || m_canvas->hasSelectedStrokes();
    case HitId::Group:
        return m_canvas->canGroupSelection() || m_canvas->canUngroupSelection();
    case HitId::Lock:
        return m_canvas->hasLockableSelection();
    case HitId::Base:
        return m_canvas->isPresentationDocument();
    default:
        return false;
    }
}

EditorSelectionMoreMenu::HitId EditorSelectionMoreMenu::hitAt(const QPointF& pos, QString* outTip) const {
    for (const auto& zone : zones()) {
        if (actionEnabled(zone.id) && zone.rect.contains(pos)) {
            if (outTip) *outTip = zone.tip;
            return zone.id;
        }
    }
    if (outTip) outTip->clear();
    return HitId::None;
}

void EditorSelectionMoreMenu::openAbove(const QRect& moreBtnInParent, const QSize& bounds) {
    setFixedHeight(menuHeight());
    const int margin = 10;
    const int x = std::clamp(moreBtnInParent.right() - width() + 1,
                             margin, std::max(margin, bounds.width() - width() - margin));
    const int y = std::clamp(moreBtnInParent.top() - height() - 10,
                             margin, std::max(margin, bounds.height() - height() - margin));
    move(x, y);
    m_hover = HitId::None;
    show();
    raise();
    if (!tokens::reducedMotion()) {
        m_openAnim->stop();
        m_openT = 0.0;
        setRevealProgress(0.0);
        m_openAnim->setStartValue(0.0);
        m_openAnim->setEndValue(1.0);
        m_openAnim->start();
    } else {
        m_openT = 1.0;
        setRevealProgress(1.0);
    }
    emit visibilityChanged();
    update();
}

void EditorSelectionMoreMenu::closeMenu() {
    if (!isVisible())
        return;
    m_openAnim->stop();
    m_hover = HitId::None;
    hide();
    emit closed();
    emit visibilityChanged();
}

void EditorSelectionMoreMenu::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (m_openT < 0.999) {
        p.setOpacity(m_openT);
        const qreal scale = 0.97 + 0.03 * m_openT;
        p.translate(width(), height());
        p.scale(scale, scale);
        p.translate(-width(), -height() + (1.0 - m_openT) * 6.0);
    }

    const QVector<Zone> zones = this->zones();
    const auto zone = [&zones](HitId id) -> const Zone* {
        for (const auto& value : zones)
            if (value.id == id) return &value;
        return nullptr;
    };
    const QColor tileBg = m_dark ? QColor(255, 255, 255, 10) : m_pal.subtle;
    const QColor tileHover = m_dark ? QColor(255, 255, 255, 22) : m_pal.hover;
    const QColor textCol = m_dark ? QColor("#D4D4D8") : m_pal.text;
    const QColor iconCol = m_dark ? QColor("#C4C6CF") : m_pal.icon;

    auto drawQuick = [&](HitId id, const QString& icon, const QString& pack, const QString& label) {
        const Zone* value = zone(id);
        if (!value) return;
        p.setPen(Qt::NoPen);
        p.setBrush(m_hover == id ? tileHover : tileBg);
        p.drawRoundedRect(value->rect, 10.0, 10.0);
        paintUiIcon(&p, QRectF(value->rect.center().x() - 9.5, value->rect.top() + 8.0, 19.0, 19.0),
                    icon, iconCol, pack);
        p.setFont(editorFont(11.0, QFont::Medium));
        p.setPen(textCol);
        p.drawText(QRectF(value->rect.left(), value->rect.bottom() - 19.0, value->rect.width(), 16.0),
                   Qt::AlignCenter, label);
    };
    drawQuick(HitId::Cut, QStringLiteral("cut"), QStringLiteral("editor"), QStringLiteral("Cortar"));
    drawQuick(HitId::Copy, QStringLiteral("copy"), QStringLiteral("ui"), QStringLiteral("Copiar"));

    p.setPen(QPen(m_dark ? QColor(255, 255, 255, 18) : m_pal.borderSoft, 1.0));
    p.drawLine(QPointF(12.0, 64.5), QPointF(width() - 12.0, 64.5));
    p.setFont(editorFont(13.0, QFont::Medium));
    p.setPen(textCol);
    p.drawText(QRectF(16.0, 70.0, 100.0, 38.0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Voltear"));
    p.drawText(QRectF(16.0, 108.0, 100.0, 38.0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Orden"));

    auto drawPair = [&](HitId id, const QString& icon) {
        const Zone* value = zone(id);
        if (!value) return;
        const bool enabled = actionEnabled(id);
        p.save();
        if (!enabled) p.setOpacity(0.35);
        p.setPen(Qt::NoPen);
        p.setBrush(m_hover == id ? tileHover : tileBg);
        p.drawRoundedRect(value->rect, 8.0, 8.0);
        paintUiIcon(&p, QRectF(value->rect.center().x() - 8.5, value->rect.center().y() - 8.5, 17.0, 17.0),
                    icon, iconCol, QStringLiteral("editor"));
        p.restore();
    };
    drawPair(HitId::FlipH, QStringLiteral("flip-h"));
    drawPair(HitId::FlipV, QStringLiteral("flip-v"));
    drawPair(HitId::Front, QStringLiteral("front"));
    drawPair(HitId::Back, QStringLiteral("back"));

    p.setPen(QPen(m_dark ? QColor(255, 255, 255, 18) : m_pal.borderSoft, 1.0));
    p.drawLine(QPointF(12.0, 150.5), QPointF(width() - 12.0, 150.5));

    const bool ungroup = m_canvas && m_canvas->canUngroupSelection();
    const bool locked = m_canvas && m_canvas->isSelectionLocked();
    const bool baseLayer = m_canvas && m_canvas->isSelectionBaseLayer();
    auto drawRow = [&](HitId id, const QString& icon, const QString& label,
                       const QString& shortcut = {}, bool checked = false) {
        const Zone* value = zone(id);
        if (!value) return;
        if (m_hover == id) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(255, 255, 255, 15) : m_pal.hover);
            p.drawRoundedRect(value->rect, 9.0, 9.0);
        }
        paintUiIcon(&p, QRectF(value->rect.left() + 10.0, value->rect.center().y() - 8.5, 17.0, 17.0),
                    icon, m_dark ? QColor("#9A9CA6") : m_pal.muted, QStringLiteral("editor"));
        p.setFont(editorFont(id == HitId::Base ? 11.0 : 13.0, QFont::Medium));
        p.setPen(textCol);
        const qreal rightReserve = checked ? 28.0 : 10.0;
        p.drawText(QRectF(value->rect.left() + 37.0, value->rect.top(),
                          value->rect.width() - 47.0 - rightReserve, value->rect.height()),
                   Qt::AlignLeft | Qt::AlignVCenter, label);
        if (!shortcut.isEmpty()) {
            p.setFont(editorFont(11.5, QFont::Normal));
            p.setPen(m_dark ? QColor("#6B6E7A") : m_pal.muted);
            p.drawText(QRectF(value->rect.left(), value->rect.top(), value->rect.width() - 10.0, value->rect.height()),
                       Qt::AlignRight | Qt::AlignVCenter, shortcut);
        }
        if (checked)
            paintUiIcon(&p, QRectF(value->rect.right() - 24.0, value->rect.center().y() - 7.0, 14.0, 14.0),
                        QStringLiteral("check"), m_pal.accent, QStringLiteral("ui"));
    };
    drawRow(HitId::Group, QStringLiteral("group"),
            ungroup ? QStringLiteral("Desagrupar") : QStringLiteral("Agrupar"), QStringLiteral("Ctrl+G"));
    drawRow(HitId::Lock, locked ? QStringLiteral("unlock") : QStringLiteral("lock"),
            locked ? QStringLiteral("Desbloquear") : QStringLiteral("Bloquear"));
    drawRow(HitId::Base, QStringLiteral("lock"),
            baseLayer ? QStringLiteral("Quitar de la base de diapo") : QStringLiteral("Fijar como base de diapo"),
            {}, baseLayer);
}

void EditorSelectionMoreMenu::mouseMoveEvent(QMouseEvent* e) {
    QString tip;
    const HitId hit = hitAt(e->position(), &tip);
    if (hit != m_hover) {
        m_hover = hit;
        setCursor(hit != HitId::None ? Qt::PointingHandCursor : Qt::ArrowCursor);
        setToolTip(tip);
        update();
    }
}

void EditorSelectionMoreMenu::leaveEvent(QEvent*) {
    if (m_hover != HitId::None) {
        m_hover = HitId::None;
        setCursor(Qt::ArrowCursor);
        setToolTip(QString());
        update();
    }
}

void EditorSelectionMoreMenu::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton || !m_canvas)
        return;
    switch (hitAt(e->position())) {
    case HitId::Cut: m_canvas->cutSelection(); closeMenu(); break;
    case HitId::Copy: m_canvas->copySelection(); closeMenu(); break;
    case HitId::FlipH: m_canvas->flipSelectionHorizontal(); break;
    case HitId::FlipV: m_canvas->flipSelectionVertical(); break;
    case HitId::Front: m_canvas->bringSelectionToFront(); break;
    case HitId::Back: m_canvas->sendSelectionToBack(); break;
    case HitId::Group:
        if (m_canvas->canUngroupSelection()) m_canvas->ungroupSelection();
        else m_canvas->groupSelection();
        closeMenu();
        break;
    case HitId::Lock:
        m_canvas->toggleLockSelection();
        closeMenu();
        break;
    case HitId::Base:
        m_canvas->toggleSelectionBaseLayer();
        closeMenu();
        break;
    default: break;
    }
}

// ---------------- EditorContextCapsule (C3 dos pisos) ----------------

EditorContextCapsule::EditorContextCapsule(CanvasWidget* canvas, QWidget* parent)
    : QWidget(parent),
      m_canvas(canvas) {
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_StyledBackground, false);
    setFocusPolicy(Qt::NoFocus);
    m_pal = editorPaletteFor(false);

    auto* vbox = new QVBoxLayout(this);
    vbox->setContentsMargins(0, 0, 0, 0);
    vbox->setSpacing(6);

    m_topCard = new EditorGlassCard(this);
    m_topCard->setRole(EditorGlassCard::Role::ContextCapsule);
    m_topCard->setCornerRadius(16.0);
    m_topLayout = new QHBoxLayout(m_topCard);
    m_topLayout->setContentsMargins(5, 5, 5, 5);
    m_topLayout->setSpacing(2);
    m_topCard->hide();

    m_bottomCard = new EditorGlassCard(this);
    m_bottomCard->setRole(EditorGlassCard::Role::ContextCapsule);
    m_bottomCard->setCornerRadius(16.0);
    m_bottomLayout = new QHBoxLayout(m_bottomCard);
    m_bottomLayout->setContentsMargins(5, 5, 5, 5);
    m_bottomLayout->setSpacing(2);

    vbox->addWidget(m_topCard, 0, Qt::AlignHCenter);
    vbox->addWidget(m_bottomCard, 0, Qt::AlignHCenter);

    m_moreMenu = new EditorSelectionMoreMenu(canvas, parent);
    connect(m_moreMenu, &EditorSelectionMoreMenu::closed, this, [this] {
        if (m_moreBtn)
            m_moreBtn->setActive(false);
    });
    connect(m_moreMenu, &EditorSelectionMoreMenu::visibilityChanged,
            this, &EditorContextCapsule::moreMenuVisibilityChanged);

    m_fontPopover = new EditorFontPopover(parent);
    connect(m_fontPopover, &EditorFontPopover::visibilityChanged,
            this, &EditorContextCapsule::fontPopoverVisibilityChanged);
    connect(m_fontPopover, &EditorFontPopover::fontPicked, this, [this](int famIdx) {
        if (!m_canvas) return;
        const InlineTextState cur = m_canvas->inlineTextState();
        m_canvas->setInlineTextStyle(famIdx, cur.fontSize, cur.bold, cur.italic);
        m_lastSignature.clear();
        syncFromCanvas();
    });

    m_rectFillPopover = new EditorRectFillPopover(parent);
    connect(m_rectFillPopover, &EditorRectFillPopover::visibilityChanged,
            this, &EditorContextCapsule::rectFillPopoverVisibilityChanged);
    connect(m_rectFillPopover, &EditorRectFillPopover::fillChanged, this,
            [this](const QColor& col, double op, bool recordUndo) {
                if (!m_canvas)
                    return;
                m_canvas->setSelectedRectFill(col, op, recordUndo);
                if (m_updateRectFillSwatch)
                    m_updateRectFillSwatch(col, op);
            });

    m_revealAnim = new QVariantAnimation(this);
    m_revealAnim->setDuration(240); // 200 ms inferior + 40 ms delay superior
    m_revealAnim->setEasingCurve(QEasingCurve::Linear);
    connect(m_revealAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        const qreal elapsed = v.toReal() * 240.0;
        const QEasingCurve out = editorEasingOut();
        const qreal botT = out.valueForProgress(std::clamp(elapsed / 200.0, 0.0, 1.0));
        const qreal topT = out.valueForProgress(std::clamp((elapsed - 40.0) / 200.0, 0.0, 1.0));
        m_bottomCard->setRevealProgress(botT);
        m_topCard->setRevealProgress(topT);
    });

    hide();
}

void EditorContextCapsule::setDropdownOpener(DropdownRequestFn fn) {
    m_dropdownOpener = std::move(fn);
}

void EditorContextCapsule::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    m_topCard->applyEditorTheme(dark);
    m_bottomCard->applyEditorTheme(dark);
    if (m_moreMenu)
        m_moreMenu->applyEditorTheme(dark);
    if (m_fontPopover)
        m_fontPopover->applyEditorTheme(dark);
    if (m_rectFillPopover)
        m_rectFillPopover->applyEditorTheme(dark);
    m_lastSignature.clear();
    syncFromCanvas();
}

void EditorContextCapsule::closeMoreMenu() {
    if (m_moreMenu)
        m_moreMenu->closeMenu();
}

void EditorContextCapsule::closeFontPopover() {
    if (m_fontPopover)
        m_fontPopover->closePopover();
}

void EditorContextCapsule::closeRectFillPopover() {
    if (m_rectFillPopover)
        m_rectFillPopover->closePopover();
}

void EditorContextCapsule::clearLayout(QHBoxLayout* lay) {
    while (QLayoutItem* item = lay->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }
}

void EditorContextCapsule::playRevealAnimation(bool hasTop) {
    if (tokens::reducedMotion()) {
        m_bottomCard->setRevealProgress(1.0);
        m_topCard->setRevealProgress(1.0);
        return;
    }
    m_revealAnim->stop();
    m_revealAnim->setDuration(hasTop ? 240 : 200);
    m_bottomCard->setRevealProgress(0.0);
    m_topCard->setRevealProgress(0.0);
    m_revealAnim->setStartValue(0.0);
    m_revealAnim->setEndValue(1.0);
    m_revealAnim->start();
}

void EditorContextCapsule::syncFromCanvas() {
    if (m_draggingSlider)
        return;

    const bool isEditingText = m_canvas && m_canvas->isInlineTextEditing();
    if (!m_canvas || (!m_canvas->isDrawingPolyline() && !m_canvas->hasSelection() && !isEditingText)) {
        m_lastSignature.clear();
        m_variantsOpen = false;
        m_pizzaIconWidget = nullptr;
        closeMoreMenu();
        closeFontPopover();
        closeRectFillPopover();
        if (isVisible()) {
            hide();
            emit layoutChanged();
        }
        return;
    }

    int famVal = 0;
    const ShapeFamily fam = m_canvas->hasSelectedShape() ? m_canvas->selectedShapeFamily(&famVal) : ShapeFamily::None;
    const SelectionStyle st = m_canvas->selectionStyle();
    const bool isPolyline = m_canvas->isDrawingPolyline();
    const bool isPdfRegion = m_canvas->hasPdfRegionSelection();
    const bool isAxes = m_canvas->hasSelectedAxes();
    const bool isImage = m_canvas->hasExtractableImage();
    const bool isStickerImg = isImage && m_canvas->selectedImageIsSticker();
    const bool isAnimImg = isImage && m_canvas->selectedImageIsAnimated();
    const bool animPaused = isAnimImg && m_canvas->selectedImageAnimatedPaused();
    const bool isFavSticker = isStickerImg && m_canvas->selectedImageIsFavoriteSticker();
    const bool isLockedImg = isImage && m_canvas->selectedImageIsLocked();
    const bool isShape = m_canvas->hasSelectedShape();
    const bool isAngle = isShape && st.label.has_value();
    const bool isStrokes = m_canvas->hasLassoSelection() && m_canvas->hasSelectedStrokes();
    const bool isText = isEditingText || (m_canvas->hasSelectedText() && !isShape && !isStrokes && !isImage);
    const bool onPdfPage = m_canvas->currentPageHasPdf();
    const bool editableField = isAxes || isAngle;
    const InlineTextState tst = isText ? m_canvas->inlineTextState() : InlineTextState{};
    const QStringList latexAlts = (isText && tst.isLatex && !isEditingText)
        ? m_canvas->selectedLatexAlternatives() : QStringList{};
    const QString activeLatex = (isText && tst.isLatex && !isEditingText)
        ? m_canvas->selectedLatexText().trimmed() : QString{};
    const QVector<SpellIssue> spellIssues = (isText && !tst.isLatex && !isEditingText)
        ? m_canvas->selectedTextSpellIssues() : QVector<SpellIssue>{};
    const bool hasAngles = (isShape && !editableField) ? m_canvas->selectedShapeHasAngles() : false;
    const bool isToolRect = isShape && !editableField && m_canvas->selectedShapeIsToolRect();
    if (!isToolRect)
        closeRectFillPopover();
    const int sweepRounded = (isShape && fam == ShapeFamily::Circle && famVal != 3)
        ? (qRound(m_canvas->selectedCircleSweepDegrees() / 15.0) * 15) : 360;
    const int elemCount = m_canvas->hasLassoSelection() ? m_canvas->selectedElementCount() : 0;

    QString sig = QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8|%9|%10|%11|%12|%13")
                      .arg(m_dark)
                      .arg(isPolyline)
                      .arg(isPdfRegion)
                      .arg(isAxes)
                      .arg(isImage ? (1 + (isStickerImg ? 2 : 0) + (isAnimImg ? 4 : 0)
                                      + (animPaused ? 8 : 0) + (isFavSticker ? 16 : 0)
                                      + (isLockedImg ? 32 : 0)) : 0)
                      .arg(isShape)
                      .arg(int(fam))
                      .arg(isAngle)
                      .arg(isStrokes)
                      .arg(isText)
                      .arg(isEditingText)
                      .arg(elemCount)
                      .arg(onPdfPage);
    if (isText) {
        sig += QStringLiteral("|T:%1:%2:%3:%4:%5:%6:%7:%8:%9:%10")
                   .arg(tst.fontFamilyIndex).arg(qRound(tst.fontSize)).arg(tst.bold).arg(tst.italic)
                   .arg(int(tst.align)).arg(int(tst.listKind)).arg(int(tst.effect))
                   .arg(tst.effectColor.rgba()).arg(tst.baseLayer).arg(tst.isLatex);
        if (tst.isLatex && !isEditingText && latexAlts.size() > 1) {
            sig += QStringLiteral("|LA:") + activeLatex + QChar(0x1E) + latexAlts.join(QChar(0x1F));
        } else if (!tst.isLatex && !isEditingText && !spellIssues.isEmpty()) {
            const SpellIssue& first = spellIssues.first();
            const QString firstSugg = first.suggestions.isEmpty() ? QString() : first.suggestions.first();
            sig += QStringLiteral("|SP:%1:%2:%3:%4")
                       .arg(spellIssues.size())
                       .arg(first.start)
                       .arg(first.original, firstSugg);
        }
    }
    if (!editableField && isShape) {
        const int sigFamVal = (fam == ShapeFamily::Circle) ? (famVal == 3 ? 3 : 0) : famVal;
        sig += QStringLiteral("|%1|%2|%3|%4|%5|%6")
                   .arg(sigFamVal)
                   .arg(int(st.pattern.value_or(LinePattern::Solid)))
                   .arg(int(st.ending.value_or(LineEnding::None)))
                   .arg(hasAngles ? 1 : 0)
                   .arg(sweepRounded)
                   .arg(isToolRect ? 1 : 0);
        sig += m_variantsOpen ? QStringLiteral("|VO") : QString();
    }

    const bool wasVisible = isVisible();
    if (sig == m_lastSignature && wasVisible) {
        const QColor curCol = st.color.value_or(m_canvas ? m_canvas->inkColor() : m_pal.text);
        if (m_updateSwatchColor)
            m_updateSwatchColor(curCol);
        if (isToolRect && m_updateRectFillSwatch)
            m_updateRectFillSwatch(m_canvas->selectedRectFillColor(), m_canvas->selectedRectFillOpacity());
        return;
    }
    m_lastSignature = sig;

    m_pizzaIconWidget = nullptr;
    m_updateSwatchColor = {};
    m_updateRectFillSwatch = {};
    clearLayout(m_topLayout);
    clearLayout(m_bottomLayout);

    auto makeSep = [this](QHBoxLayout* lay, QWidget* host) {
        auto* wrap = new QWidget(host);
        wrap->setFixedSize(11, 22); // 5 px izq + 1 px divisor + 5 px der
        auto* hl = new QHBoxLayout(wrap);
        hl->setContentsMargins(5, 0, 5, 0);
        auto* div = new QWidget(wrap);
        div->setFixedSize(1, 22);
        div->setStyleSheet(QStringLiteral("background: %1;")
                               .arg(m_dark ? QStringLiteral("rgba(255,255,255,0.08)")
                                           : m_pal.border.name(QColor::HexArgb)));
        hl->addWidget(div);
        lay->addWidget(wrap);
    };

    auto addDupAndDel = [this](QHBoxLayout* lay, QWidget* host) {
        auto* dupBtn = new EditorIconButton(QStringLiteral("copy"), QStringLiteral("ui"), host);
        dupBtn->setFixedSize(34, 34);
        dupBtn->setIconSizePx(20.0);
        dupBtn->applyEditorTheme(m_dark);
        dupBtn->setToolTip(QStringLiteral("Duplicar"));
        connect(dupBtn, &EditorIconButton::clicked, this, [this] {
            if (m_canvas) m_canvas->duplicateSelection();
        });
        lay->addWidget(dupBtn);

        auto* delBtn = new EditorIconButton(QStringLiteral("trash"), QStringLiteral("ui"), host);
        delBtn->setFixedSize(34, 34);
        delBtn->setIconSizePx(20.0);
        delBtn->setDanger(true);
        delBtn->applyEditorTheme(m_dark);
        delBtn->setToolTip(QStringLiteral("Eliminar"));
        connect(delBtn, &EditorIconButton::clicked, this, [this] {
            if (m_canvas) m_canvas->deleteSelection();
        });
        lay->addWidget(delBtn);
    };

    auto addMoreButton = [this](QHBoxLayout* lay, QWidget* host) {
        auto* moreBtn = new EditorIconButton(QStringLiteral("more"), QStringLiteral("ui"), host);
        moreBtn->setFixedSize(34, 34);
        moreBtn->setIconSizePx(20.0);
        moreBtn->applyEditorTheme(m_dark);
        moreBtn->setToolTip(QStringLiteral("Más"));
        moreBtn->setActive(m_moreMenu && m_moreMenu->isVisible());
        m_moreBtn = moreBtn;
        connect(moreBtn, &EditorIconButton::clicked, this, [this, moreBtn] {
            if (!m_moreMenu || !parentWidget())
                return;
            if (m_moreMenu->isVisible()) {
                m_moreMenu->closeMenu();
                return;
            }
            emit transientPopoverAboutToOpen();
            const QPoint topLeft = moreBtn->mapTo(parentWidget(), QPoint(0, 0));
            QRect anchor(topLeft, moreBtn->size());
            if (m_topCard && m_topCard->isVisible())
                anchor.setTop(std::min(anchor.top(), m_topCard->mapTo(parentWidget(), QPoint(0, 0)).y()));
            m_moreMenu->openAbove(anchor, parentWidget()->size());
            moreBtn->setActive(true);
        });
        lay->addWidget(moreBtn);
    };

    auto addColorAndWedge = [this, &st](QHBoxLayout* lay, QWidget* host, bool withWidth) {
        const QColor curCol = st.color.value_or(m_canvas ? m_canvas->inkColor() : m_pal.text);
        auto* colBtn = new CapsuleColorSwatchBtn(curCol, m_dark, host);
        const QPointer<CapsuleColorSwatchBtn> colGuard(colBtn);
        m_updateSwatchColor = [colGuard](const QColor& nextCol) {
            if (colGuard)
                colGuard->setColor(nextCol);
        };
        colBtn->onClicked = [this, colBtn] {
            const QPoint p = colBtn->mapTo(parentWidget(), QPoint(0, 0));
            emit selectionColorRequested(QRect(p, colBtn->size()));
        };
        lay->addWidget(colBtn);

        if (withWidth && st.width.has_value()) {
            auto* slider = new EditorSlider(host);
            slider->setRange(0.3, 16.0, 0.1);
            slider->setExponent(2.2);
            slider->setValue(*st.width);
            slider->setFixedWidth(96);
            slider->setToolTip(QStringLiteral("Grosor"));
            slider->applyEditorTheme(m_dark);
            connect(slider, &EditorSlider::valueChanged, this, [this](double w) {
                if (!m_canvas) return;
                SelectionStyle s;
                s.width = w;
                m_canvas->setSelectionStyle(s);
            });
            lay->addWidget(slider);
        }
    };

    bool hasTopFloor = false;

    if (isPolyline) {
        auto* finishBtn = new EditorChipButton(QStringLiteral("Terminar"), m_bottomCard);
        finishBtn->setChecked(true);
        finishBtn->applyEditorTheme(m_dark);
        connect(finishBtn, &EditorChipButton::clicked, this, [this] {
            if (m_canvas) m_canvas->finishActivePolyline(false);
        });
        auto* closeBtn = new EditorChipButton(QStringLiteral("Cerrar"), m_bottomCard);
        closeBtn->applyEditorTheme(m_dark);
        connect(closeBtn, &EditorChipButton::clicked, this, [this] {
            if (m_canvas) m_canvas->finishActivePolyline(true);
        });
        m_bottomLayout->addWidget(finishBtn);
        m_bottomLayout->addWidget(closeBtn);
    } else if (isPdfRegion) {
        auto* noteBtn = new EditorChipButton(QStringLiteral("Crear apunte"), m_bottomCard);
        noteBtn->setChecked(true);
        noteBtn->setToolTip(QStringLiteral("Crear marcador numerado y hoja de apuntes con este recorte"));
        noteBtn->applyEditorTheme(m_dark);
        connect(noteBtn, &EditorChipButton::clicked, this, [this] {
            if (m_canvas) m_canvas->createNoteFromPdfRegion();
        });
        auto* vecBtn = new EditorChipButton(QStringLiteral("Vectorizar"), m_bottomCard);
        vecBtn->setIcon(QStringLiteral("vector"), QStringLiteral("editor"));
        vecBtn->setToolTip(QStringLiteral("Vectorizar solo figuras geométricas editables (vértices imantables, sin texto)"));
        vecBtn->applyEditorTheme(m_dark);
        connect(vecBtn, &EditorChipButton::clicked, this, &EditorContextCapsule::vectorizeRequested);
        auto* texBtn = new EditorChipButton(QStringLiteral("Extraer LaTeX"), m_bottomCard);
        texBtn->setIcon(QStringLiteral("wand"), QStringLiteral("tools"));
        texBtn->setToolTip(QStringLiteral("Extraer fórmulas y texto en LaTeX editable desde este recorte"));
        texBtn->applyEditorTheme(m_dark);
        connect(texBtn, &EditorChipButton::clicked, this, &EditorContextCapsule::extractLatexRequested);
        auto* copyBtn = new EditorChipButton(QStringLiteral("Copiar"), m_bottomCard);
        copyBtn->setToolTip(QStringLiteral("Copiar esta zona del PDF como imagen"));
        copyBtn->applyEditorTheme(m_dark);
        connect(copyBtn, &EditorChipButton::clicked, this, [this] {
            if (m_canvas) m_canvas->copyPdfRegionCrop();
        });
        auto* dismissBtn = new EditorIconButton(QStringLiteral("close"), QStringLiteral("ui"), m_bottomCard);
        dismissBtn->setFixedSize(30, 30);
        dismissBtn->setIconSizePx(14.0);
        dismissBtn->applyEditorTheme(m_dark);
        connect(dismissBtn, &EditorIconButton::clicked, this, [this] {
            if (m_canvas) m_canvas->clearPdfRegionSelection();
        });
        m_bottomLayout->addWidget(noteBtn);
        m_bottomLayout->addWidget(vecBtn);
        m_bottomLayout->addWidget(texBtn);
        m_bottomLayout->addWidget(copyBtn);
        m_bottomLayout->addWidget(dismissBtn);
    } else if (isAxes) {
        auto* lbl = new QLabel(QStringLiteral("f(x) ="), m_bottomCard);
        lbl->setFont(editorFont(12.0, QFont::DemiBold));
        lbl->setStyleSheet(QStringLiteral("color: %1; padding: 0 6px;").arg(m_pal.muted.name()));
        m_bottomLayout->addWidget(lbl);

        auto* edit = new EditorLineEdit(m_bottomCard);
        edit->applyEditorTheme(m_dark);
        edit->setFixedSize(136, 30);
        edit->setText(m_canvas->selectedAxesFunction());
        connect(edit, &QLineEdit::editingFinished, this, [this, edit] {
            if (m_canvas) m_canvas->setSelectedAxesFunction(edit->text());
        });
        connect(edit, &QLineEdit::returnPressed, this, [this, edit] {
            if (m_canvas) m_canvas->setSelectedAxesFunction(edit->text());
        });
        m_bottomLayout->addWidget(edit);
        makeSep(m_bottomLayout, m_bottomCard);
        addDupAndDel(m_bottomLayout, m_bottomCard);
        addMoreButton(m_bottomLayout, m_bottomCard);
    } else if (isImage && isStickerImg) {
        if (isAnimImg) {
            auto* ppBtn = new CapsulePlayPauseBtn(animPaused, m_dark, m_bottomCard);
            ppBtn->onClicked = [this] {
                if (m_canvas) m_canvas->toggleSelectedImageAnimatedPaused();
            };
            m_bottomLayout->addWidget(ppBtn);
        }

        auto* flipBtn = new EditorIconButton(QStringLiteral("flip-h"), QStringLiteral("editor"), m_bottomCard);
        flipBtn->setFixedSize(34, 34);
        flipBtn->setIconSizePx(19.0);
        flipBtn->applyEditorTheme(m_dark);
        flipBtn->setToolTip(QStringLiteral("Voltear horizontal"));
        connect(flipBtn, &EditorIconButton::clicked, this, [this] {
            if (m_canvas) m_canvas->flipSelectedImageHorizontal();
        });
        m_bottomLayout->addWidget(flipBtn);

        auto* favBtn = new EditorIconButton(QStringLiteral("star"), QStringLiteral("ui"), m_bottomCard);
        favBtn->setFixedSize(34, 34);
        favBtn->setIconSizePx(18.0);
        favBtn->applyEditorTheme(m_dark);
        favBtn->setActive(isFavSticker);
        favBtn->setToolTip(isFavSticker ? QStringLiteral("Quitar de favoritos") : QStringLiteral("Guardar en favoritos"));
        connect(favBtn, &EditorIconButton::clicked, this, [this] {
            if (m_canvas) {
                m_canvas->toggleSelectedImageFavoriteSticker();
                emit elementSaved();
            }
        });
        m_bottomLayout->addWidget(favBtn);

        auto* lockBtn = new EditorIconButton(
            isLockedImg ? QStringLiteral("unlock") : QStringLiteral("lock"),
            QStringLiteral("editor"), m_bottomCard);
        lockBtn->setFixedSize(34, 34);
        lockBtn->setIconSizePx(18.0);
        lockBtn->applyEditorTheme(m_dark);
        lockBtn->setActive(isLockedImg);
        lockBtn->setToolTip(isLockedImg ? QStringLiteral("Desbloquear") : QStringLiteral("Fijar sticker"));
        connect(lockBtn, &EditorIconButton::clicked, this, [this] {
            if (m_canvas) m_canvas->toggleLockSelection();
        });
        m_bottomLayout->addWidget(lockBtn);

        makeSep(m_bottomLayout, m_bottomCard);
        addDupAndDel(m_bottomLayout, m_bottomCard);
    } else if (isImage) {
        auto* cropBtn = new EditorChipButton(QStringLiteral("Recortar"), m_bottomCard);
        cropBtn->setIcon(QStringLiteral("crop"), QStringLiteral("editor"));
        cropBtn->applyEditorTheme(m_dark);
        connect(cropBtn, &EditorChipButton::clicked, this, [this] {
            if (m_canvas) m_canvas->cropSelectedImageInteractiveOrRatio(0.0);
        });
        m_bottomLayout->addWidget(cropBtn);

        auto* vecBtn = new EditorChipButton(QStringLiteral("Vectorizar"), m_bottomCard);
        vecBtn->setIcon(QStringLiteral("vector"), QStringLiteral("editor"));
        vecBtn->setToolTip(QStringLiteral("Vectorizar solo figuras geométricas editables (vértices imantables, sin texto)"));
        vecBtn->applyEditorTheme(m_dark);
        connect(vecBtn, &EditorChipButton::clicked, this, &EditorContextCapsule::vectorizeRequested);
        m_bottomLayout->addWidget(vecBtn);

        auto* texBtn = new EditorChipButton(QStringLiteral("Extraer LaTeX"), m_bottomCard);
        texBtn->setIcon(QStringLiteral("wand"), QStringLiteral("tools"));
        texBtn->setToolTip(QStringLiteral("Extraer fórmulas y texto en LaTeX vectorial editable"));
        texBtn->applyEditorTheme(m_dark);
        connect(texBtn, &EditorChipButton::clicked, this, &EditorContextCapsule::extractLatexRequested);
        m_bottomLayout->addWidget(texBtn);

        auto* fullBtn = new EditorChipButton(QStringLiteral("Digitalizar"), m_bottomCard);
        fullBtn->setToolTip(QStringLiteral("Digitalizar problema completo: enunciado + fórmulas + figura"));
        fullBtn->applyEditorTheme(m_dark);
        connect(fullBtn, &EditorChipButton::clicked, this, &EditorContextCapsule::digitizeProblemRequested);
        m_bottomLayout->addWidget(fullBtn);

        auto* opSlider = new EditorSlider(m_bottomCard);
        opSlider->setRange(15.0, 100.0, 5.0);
        opSlider->setValue(m_canvas->selectedImageOpacity() * 100.0);
        opSlider->setFixedWidth(78);
        opSlider->applyEditorTheme(m_dark);
        connect(opSlider, &EditorSlider::valueChanged, this, [this](double pct) {
            if (m_canvas) m_canvas->setSelectedImageOpacity(pct / 100.0);
        });
        m_bottomLayout->addWidget(opSlider);

        makeSep(m_bottomLayout, m_bottomCard);
        addDupAndDel(m_bottomLayout, m_bottomCard);
        addMoreButton(m_bottomLayout, m_bottomCard);
    } else if (isShape && isAngle) {
        addColorAndWedge(m_bottomLayout, m_bottomCard, true);
        makeSep(m_bottomLayout, m_bottomCard);
        auto* edit = new EditorLineEdit(m_bottomCard);
        edit->applyEditorTheme(m_dark);
        edit->setFixedSize(76, 30);
        edit->setPlaceholderText(QStringLiteral("Auto"));
        edit->setText(st.label.value_or(QString()));
        connect(edit, &QLineEdit::editingFinished, this, [this, edit] {
            if (!m_canvas) return;
            SelectionStyle next;
            next.label = edit->text().trimmed();
            m_canvas->setSelectionStyle(next);
        });
        m_bottomLayout->addWidget(edit);
        makeSep(m_bottomLayout, m_bottomCard);
        addDupAndDel(m_bottomLayout, m_bottomCard);
        // Sin «⋯»: el clic derecho sobre la figura ya abre ese menú.
    } else if (isShape) {
        const bool closed = st.filled.has_value() || st.fillColor.has_value()
                         || (fam != ShapeFamily::None && !(fam == ShapeFamily::Circle && famVal == 1));
        const LinePattern curPat = st.pattern.value_or(LinePattern::Solid);
        const LineEnding curEnd = st.ending.value_or(LineEnding::None);
        const bool isDim = (curPat == LinePattern::Dimension);

        // PISO INFERIOR: Color · [Relleno si es Rectángulo de Figuras] · Cuña · | · Estilo · | · Duplicar · Eliminar
        if (isToolRect) {
            addColorAndWedge(m_bottomLayout, m_bottomCard, false);
            auto* fillBtn = new CapsuleRectFillBtn(
                m_canvas->selectedRectFillColor(),
                m_canvas->selectedRectFillOpacity(),
                m_rectFillPopover && m_rectFillPopover->isVisible(),
                m_dark, m_bottomCard);
            const QPointer<CapsuleRectFillBtn> fillGuard(fillBtn);
            m_updateRectFillSwatch = [fillGuard](const QColor& col, double op) {
                if (fillGuard)
                    fillGuard->setFill(col, op);
            };
            fillBtn->onClicked = [this, fillBtn] {
                if (!m_rectFillPopover || !parentWidget() || !m_canvas)
                    return;
                if (m_rectFillPopover->isVisible()) {
                    m_rectFillPopover->closePopover();
                    fillBtn->setActive(false);
                } else {
                    emit transientPopoverAboutToOpen();
                    const QPoint tl = fillBtn->mapTo(parentWidget(), QPoint(0, 0));
                    const QColor borderCol = m_canvas->selectionStyle().color.value_or(m_canvas->inkColor());
                    m_rectFillPopover->openAbove(
                        QRect(tl, fillBtn->size()), parentWidget()->size(),
                        m_canvas->toolPalette(ToolType::Shape),
                        m_canvas->selectedRectFillColor(),
                        borderCol,
                        m_canvas->selectedRectFillOpacity());
                    fillBtn->setActive(true);
                }
            };
            m_bottomLayout->addWidget(fillBtn);
            if (st.width.has_value()) {
                auto* slider = new EditorSlider(m_bottomCard);
                slider->setRange(0.3, 16.0, 0.1);
                slider->setExponent(2.2);
                slider->setValue(*st.width);
                slider->setFixedWidth(96);
                slider->setToolTip(QStringLiteral("Grosor"));
                slider->applyEditorTheme(m_dark);
                connect(slider, &EditorSlider::valueChanged, this, [this](double w) {
                    if (!m_canvas) return;
                    SelectionStyle s;
                    s.width = w;
                    m_canvas->setSelectionStyle(s);
                });
                m_bottomLayout->addWidget(slider);
            }
        } else {
            addColorAndWedge(m_bottomLayout, m_bottomCard, true);
        }
        makeSep(m_bottomLayout, m_bottomCard);
        auto* styleSeg = new CapsuleStyleSeg(curPat, isDim, m_dark, m_bottomCard);
        styleSeg->onPicked = [this](LinePattern pat) {
            if (!m_canvas) return;
            SelectionStyle s;
            s.pattern = pat;
            m_canvas->setSelectionStyle(s);
            m_lastSignature.clear();
            syncFromCanvas();
        };
        m_bottomLayout->addWidget(styleSeg);
        makeSep(m_bottomLayout, m_bottomCard);
        addDupAndDel(m_bottomLayout, m_bottomCard);
        // Sin «⋯»: el clic derecho sobre la figura ya abre ese menú.

        // PISO SUPERIOR: variantes con glifo + nombre completo
        auto addAnglesChip = [this, hasAngles] {
            auto* angChip = new CapsuleVariantChip(
                QString(), hasAngles, m_dark,
                [](QPainter& p, const QRectF& r, const QColor& c) {
                    paintUiIcon(&p, r, QStringLiteral("shp-angle"), c, QStringLiteral("editor"));
                },
                m_topCard);
            angChip->setToolTip(QStringLiteral("Ángulos"));
            angChip->onClicked = [this] {
                if (m_canvas) m_canvas->toggleSelectedShapeAngles();
                m_lastSignature.clear();
                syncFromCanvas();
            };
            m_topLayout->addWidget(angChip);

            if (hasAngles && m_canvas) {
                auto* angSlider = new EditorSlider(m_topCard);
                angSlider->setRange(14.0, 160.0, 2.0);
                angSlider->setValue(m_canvas->selectedShapeAnglesRadius());
                angSlider->setFixedWidth(74);
                angSlider->setToolTip(QStringLiteral("Tamaño de los ángulos"));
                angSlider->applyEditorTheme(m_dark);
                connect(angSlider, &EditorSlider::valueChanged, this, [this](double px) {
                    if (m_canvas)
                        m_canvas->setSelectedShapeAnglesRadius(px);
                });
                m_topLayout->addWidget(angSlider);
            }
        };

        // Variantes agrupadas: un solo botón con la variante actual; al tocarlo se
        // despliegan los demás iconos (solo icono, nombre en el tooltip).
        struct VOpt { QString name; int val; };
        auto addVariantGroup = [this, &makeSep, &hasTopFloor, &addAnglesChip](
                                   ShapeFamily family, const QVector<VOpt>& opts, int curVal) {
            hasTopFloor = true;
            auto makeChip = [this, family](const VOpt& o, bool on) {
                auto* chip = new CapsuleVariantChip(
                    QString(), on, m_dark,
                    [family, v = o.val](QPainter& p, const QRectF& r, const QColor& c) {
                        paintShapeVariantGlyph(p, r, family, v, c);
                    },
                    m_topCard);
                chip->setToolTip(o.name);
                return chip;
            };
            const VOpt* cur = &opts.first();
            for (const auto& o : opts)
                if (o.val == curVal) cur = &o;
            if (!m_variantsOpen) {
                auto* chip = makeChip(*cur, true);
                chip->onClicked = [this] {
                    m_variantsOpen = true;
                    m_lastSignature.clear();
                    syncFromCanvas();
                };
                m_topLayout->addWidget(chip);
            } else {
                for (const auto& o : opts) {
                    auto* chip = makeChip(o, o.val == curVal);
                    chip->onClicked = [this, family, v = o.val] {
                        m_variantsOpen = false;
                        if (m_canvas) m_canvas->applySelectedShapeVariant(family, v);
                        m_lastSignature.clear();
                        syncFromCanvas();
                    };
                    m_topLayout->addWidget(chip);
                }
            }
            makeSep(m_topLayout, m_topCard);
            addAnglesChip();
        };

        if (closed && fam == ShapeFamily::Quad && !isToolRect) {
            addVariantGroup(ShapeFamily::Quad,
                {{QStringLiteral("Rectángulo"), 0}, {QStringLiteral("Cuadrado"), 1},
                 {QStringLiteral("Rombo"), 2}, {QStringLiteral("Paralelogramo"), 3},
                 {QStringLiteral("Trapecio isósceles"), 4}, {QStringLiteral("Trapecio rectángulo"), 5},
                 {QStringLiteral("Trapezoide (irregular)"), 6}},
                famVal);
        } else if (closed && fam == ShapeFamily::Triangle) {
            addVariantGroup(ShapeFamily::Triangle,
                {{QStringLiteral("Libre"), 0}, {QStringLiteral("Isósceles"), 1},
                 {QStringLiteral("Rectángulo"), 2}, {QStringLiteral("Equilátero"), 3}},
                famVal);
        } else if (closed && fam == ShapeFamily::Polygon) {
            addVariantGroup(ShapeFamily::Polygon,
                {{QStringLiteral("5 lados"), 5}, {QStringLiteral("6 lados"), 6},
                 {QStringLiteral("7 lados"), 7}, {QStringLiteral("8 lados"), 8}},
                famVal);
        } else if (fam == ShapeFamily::Circle) {
            // Tres opciones exclusivas, solo icono: Círculo · Elipse · Sector circular.
            hasTopFloor = true;
            const bool isEllipse = (famVal == 3);
            const double curDeg = (!isEllipse && m_canvas) ? m_canvas->selectedCircleSweepDegrees() : 360.0;
            const bool isSector = !isEllipse && curDeg < 359.5;
            auto strokePen = [](const QColor& c) {
                return QPen(c, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            };
            auto softFill = [](QColor c) { c.setAlphaF(0.16); return c; };

            auto* cChip = new CapsuleVariantChip(
                QString(), !isEllipse && !isSector, m_dark,
                [=](QPainter& p, const QRectF& r, const QColor& c) {
                    p.save();
                    p.setPen(strokePen(c));
                    p.setBrush(softFill(c));
                    p.drawEllipse(r.adjusted(2.0, 2.0, -2.0, -2.0));
                    p.restore();
                },
                m_topCard);
            cChip->setToolTip(QStringLiteral("Círculo"));
            cChip->onClicked = [this, isEllipse, isSector] {
                if (!m_canvas) return;
                if (isEllipse)
                    m_canvas->applySelectedShapeVariant(ShapeFamily::Circle, 0);
                else if (isSector)
                    m_canvas->setSelectedCircleSweepDegrees(360.0);
                m_lastSignature.clear();
                syncFromCanvas();
            };
            m_topLayout->addWidget(cChip);

            auto* eChip = new CapsuleVariantChip(
                QString(), isEllipse, m_dark,
                [=](QPainter& p, const QRectF& r, const QColor& c) {
                    p.save();
                    p.setPen(strokePen(c));
                    p.setBrush(softFill(c));
                    const qreal h = r.height() * 0.58;
                    p.drawEllipse(QRectF(r.left() + 1.0, r.center().y() - h * 0.5, r.width() - 2.0, h));
                    p.restore();
                },
                m_topCard);
            eChip->setToolTip(QStringLiteral("Elipse"));
            eChip->onClicked = [this, isEllipse] {
                if (!m_canvas || isEllipse) return;
                m_canvas->applySelectedShapeVariant(ShapeFamily::Circle, 3);
                m_lastSignature.clear();
                syncFromCanvas();
            };
            m_topLayout->addWidget(eChip);

            auto* sChip = new CapsuleVariantChip(
                QString(), isSector, m_dark,
                [=](QPainter& p, const QRectF& r, const QColor& c) {
                    // Sector de 90° que ocupa todo el icono (centro abajo-izquierda).
                    const qreal pad = 2.5;
                    const QPointF ctr(r.left() + pad, r.bottom() - pad);
                    const qreal rad = r.width() - 2.0 * pad;
                    QPainterPath pie;
                    pie.moveTo(ctr);
                    pie.arcTo(QRectF(ctr.x() - rad, ctr.y() - rad, 2.0 * rad, 2.0 * rad), 0.0, 90.0);
                    pie.closeSubpath();
                    p.save();
                    p.setPen(strokePen(c));
                    p.setBrush(softFill(c));
                    p.drawPath(pie);
                    p.restore();
                },
                m_topCard);
            sChip->setToolTip(QStringLiteral("Sector circular"));
            sChip->onClicked = [this, isEllipse, isSector] {
                if (!m_canvas || isSector) return;
                if (isEllipse)
                    m_canvas->applySelectedShapeVariant(ShapeFamily::Circle, 0);
                m_canvas->setSelectedCircleSweepDegrees(90.0);
                m_lastSignature.clear();
                syncFromCanvas();
            };
            m_topLayout->addWidget(sChip);
        } else if (!closed && fam == ShapeFamily::None) {
            // Figura abierta: Sin punta · Flecha · Doble flecha · Cota
            hasTopFloor = true;
            struct EOpt { const char* name; int glyph; LineEnding end; bool dim; };
            const EOpt opts[4] = {
                {"Sin punta", 0, LineEnding::None, false},
                {"Flecha", 1, LineEnding::Arrow, false},
                {"Doble flecha", 2, LineEnding::DoubleArrow, false},
                {"Cota", 3, LineEnding::DoubleArrow, true},
            };
            for (const auto& o : opts) {
                const bool on = o.dim ? isDim : (!isDim && curEnd == o.end);
                auto* chip = new CapsuleVariantChip(
                    QString::fromUtf8(o.name), on, m_dark,
                    [g = o.glyph](QPainter& p, const QRectF& r, const QColor& c) {
                        paintLineEndingGlyph(p, r, g, c);
                    },
                    m_topCard);
                chip->onClicked = [this, o] {
                    if (!m_canvas) return;
                    SelectionStyle s;
                    if (o.dim) {
                        s.pattern = LinePattern::Dimension;
                        s.ending = LineEnding::DoubleArrow;
                    } else {
                        s.ending = o.end;
                        if (m_canvas->selectionStyle().pattern == LinePattern::Dimension)
                            s.pattern = LinePattern::Solid;
                    }
                    m_canvas->setSelectionStyle(s);
                    m_lastSignature.clear();
                    syncFromCanvas();
                };
                m_topLayout->addWidget(chip);
            }
        }
    } else if (isText && tst.isLatex) {
        // Piso superior: alternativas OCR en 1 clic renderizadas con MicroTeX (visual antes que texto).
        if (!isEditingText && latexAlts.size() > 1) {
            hasTopFloor = true;
            for (const QString& alt : latexAlts) {
                const bool isActive = (alt == activeLatex);
                auto* chip = new CapsuleLatexAltChip(alt, isActive, m_dark, m_topCard);
                if (!isActive) {
                    chip->onClicked = [this, alt] {
                        if (!m_canvas)
                            return;
                        m_canvas->applySelectedLatexAlternative(alt);
                        m_lastSignature.clear();
                        syncFromCanvas();
                    };
                }
                m_topLayout->addWidget(chip);
            }
        }

        // Cápsula dedicada para Fórmula LaTeX vectorial: color, tamaño, editar, copiar, duplicar/borrar.
        addColorAndWedge(m_bottomLayout, m_bottomCard, false);
        makeSep(m_bottomLayout, m_bottomCard);

        auto* minusBtn = new CapsuleRepeatIconBtn(QStringLiteral("minus"), m_dark, m_bottomCard);
        minusBtn->setToolTip(QStringLiteral("Reducir fórmula"));
        minusBtn->onStep = [this] {
            if (!m_canvas) return;
            const InlineTextState cur = m_canvas->inlineTextState();
            m_canvas->setInlineTextStyle(cur.fontFamilyIndex, std::max(14.0, cur.fontSize - 3.0), cur.bold, cur.italic);
        };
        m_bottomLayout->addWidget(minusBtn);

        auto* szField = new CapsuleFontSizeField(qRound(tst.fontSize), 14, 180, m_dark, m_bottomCard);
        szField->onCommitted = [this](int sz) {
            if (!m_canvas) return;
            const InlineTextState cur = m_canvas->inlineTextState();
            m_canvas->setInlineTextStyle(cur.fontFamilyIndex, double(sz), cur.bold, cur.italic);
            QPointer<CanvasWidget> c(m_canvas);
            QTimer::singleShot(0, this, [c] {
                if (c) c->focusInlineTextEditor();
            });
        };
        m_bottomLayout->addWidget(szField);

        auto* plusBtn = new CapsuleRepeatIconBtn(QStringLiteral("plus"), m_dark, m_bottomCard);
        plusBtn->setToolTip(QStringLiteral("Aumentar fórmula"));
        plusBtn->onStep = [this] {
            if (!m_canvas) return;
            const InlineTextState cur = m_canvas->inlineTextState();
            m_canvas->setInlineTextStyle(cur.fontFamilyIndex, std::min(180.0, cur.fontSize + 3.0), cur.bold, cur.italic);
        };
        m_bottomLayout->addWidget(plusBtn);
        makeSep(m_bottomLayout, m_bottomCard);

        if (!isEditingText) {
            auto* editBtn = new CapsuleVariantChip(
                QStringLiteral("Editar LaTeX"), false, m_dark,
                [](QPainter& p, const QRectF& r, const QColor& c) {
                    paintUiIcon(&p, r, QStringLiteral("shp-radical"), c, QStringLiteral("editor"));
                },
                m_bottomCard);
            editBtn->onClicked = [this] {
                if (m_canvas) m_canvas->editSelectedLatexFormula();
            };
            m_bottomLayout->addWidget(editBtn);

            auto* copyBtn = new CapsuleVariantChip(
                QStringLiteral("Copiar LaTeX"), false, m_dark,
                [](QPainter& p, const QRectF& r, const QColor& c) {
                    paintUiIcon(&p, r, QStringLiteral("paste"), c, QStringLiteral("editor"));
                },
                m_bottomCard);
            copyBtn->onClicked = [this] {
                if (m_canvas) m_canvas->copySelectedLatex();
            };
            m_bottomLayout->addWidget(copyBtn);

            makeSep(m_bottomLayout, m_bottomCard);
            addDupAndDel(m_bottomLayout, m_bottomCard);
            addMoreButton(m_bottomLayout, m_bottomCard);
        }
    } else if (isText) {
        // Piso superior exclusivo para el autocorrector español (si no hay errores, desaparece por completo).
        if (!spellIssues.isEmpty()) {
            hasTopFloor = true;
            auto* fixAllChip = new CapsuleVariantChip(
                QStringLiteral("Autocorregir"), true, m_dark,
                [](QPainter& p, const QRectF& r, const QColor& c) {
                    paintUiIcon(&p, r, QStringLiteral("wand"), c, QStringLiteral("tools"));
                },
                m_topCard);
            fixAllChip->setToolTip(QStringLiteral("Corregir ortografía y acentos automáticamente"));
            fixAllChip->onClicked = [this] {
                if (m_canvas)
                    m_canvas->autocorrectSelectedText();
                m_lastSignature.clear();
                syncFromCanvas();
            };
            m_topLayout->addWidget(fixAllChip);

            makeSep(m_topLayout, m_topCard);

            const SpellIssue& first = spellIssues.first();
            const int maxSugg = std::min<int>(2, first.suggestions.size());
            for (int i = 0; i < maxSugg; ++i) {
                const QString& sugg = first.suggestions.at(i);
                const QString fullLabel = first.original + QStringLiteral(" \u2192 ") + sugg;
                const QString label = (fullLabel.size() <= 24) ? fullLabel : sugg;
                auto* suggChip = new CapsuleVariantChip(label, false, m_dark, nullptr, m_topCard);
                suggChip->setToolTip(QStringLiteral("Reemplazar «%1» por «%2»").arg(first.original, sugg));
                suggChip->onClicked = [this, start = first.start, len = first.length, sugg] {
                    if (m_canvas)
                        m_canvas->applySpellFixToSelectedText(start, len, sugg);
                    m_lastSignature.clear();
                    syncFromCanvas();
                };
                m_topLayout->addWidget(suggChip);
            }

            auto* ignoreChip = new CapsuleVariantChip(
                QStringLiteral("Ignorar"), false, m_dark, nullptr, m_topCard);
            ignoreChip->setToolTip(QStringLiteral("No marcar «%1» como error").arg(first.original));
            ignoreChip->onClicked = [this, word = first.original] {
                if (m_canvas)
                    m_canvas->ignoreSpellWordOnSelectedText(word);
                m_lastSignature.clear();
                syncFromCanvas();
            };
            m_topLayout->addWidget(ignoreChip);
        } else {
            hasTopFloor = false;
        }

        addColorAndWedge(m_bottomLayout, m_bottomCard, false);
        makeSep(m_bottomLayout, m_bottomCard);

        auto* fontBtn = new CapsuleFontButton(tst.fontFamilyIndex,
                                              m_fontPopover && m_fontPopover->isVisible(),
                                              m_dark, m_bottomCard);
        fontBtn->onClicked = [this, fontBtn, famIdx = tst.fontFamilyIndex] {
            if (!m_fontPopover || !parentWidget())
                return;
            if (m_fontPopover->isVisible()) {
                m_fontPopover->closePopover();
            } else {
                emit transientPopoverAboutToOpen();
                const QPoint tl = fontBtn->mapTo(parentWidget(), QPoint(0, 0));
                m_fontPopover->openAbove(QRect(tl, fontBtn->size()), parentWidget()->size(), famIdx);
            }
        };
        m_bottomLayout->addWidget(fontBtn);
        makeSep(m_bottomLayout, m_bottomCard);

        auto* minusBtn = new CapsuleRepeatIconBtn(QStringLiteral("minus"), m_dark, m_bottomCard);
        minusBtn->setToolTip(QStringLiteral("Reducir tamaño"));
        minusBtn->onStep = [this] {
            if (!m_canvas) return;
            const InlineTextState cur = m_canvas->inlineTextState();
            m_canvas->setInlineTextStyle(cur.fontFamilyIndex, std::max(10.0, cur.fontSize - 2.0), cur.bold, cur.italic);
        };
        m_bottomLayout->addWidget(minusBtn);

        auto* szField = new CapsuleFontSizeField(qRound(tst.fontSize), 10, 180, m_dark, m_bottomCard);
        szField->onCommitted = [this](int sz) {
            if (!m_canvas) return;
            const InlineTextState cur = m_canvas->inlineTextState();
            m_canvas->setInlineTextStyle(cur.fontFamilyIndex, double(sz), cur.bold, cur.italic);
            QPointer<CanvasWidget> c(m_canvas);
            QTimer::singleShot(0, this, [c] {
                if (c) c->focusInlineTextEditor();
            });
        };
        m_bottomLayout->addWidget(szField);

        auto* plusBtn = new CapsuleRepeatIconBtn(QStringLiteral("plus"), m_dark, m_bottomCard);
        plusBtn->setToolTip(QStringLiteral("Aumentar tamaño"));
        plusBtn->onStep = [this] {
            if (!m_canvas) return;
            const InlineTextState cur = m_canvas->inlineTextState();
            m_canvas->setInlineTextStyle(cur.fontFamilyIndex, std::min(180.0, cur.fontSize + 2.0), cur.bold, cur.italic);
        };
        m_bottomLayout->addWidget(plusBtn);
        makeSep(m_bottomLayout, m_bottomCard);

        auto* boldBtn = new CapsuleToggleIconBtn(QStringLiteral("bold"), tst.bold, m_dark,
                                                 QStringLiteral("Negrita"), m_bottomCard);
        boldBtn->onClicked = [this, tst] {
            if (m_canvas)
                m_canvas->setInlineTextStyle(tst.fontFamilyIndex, tst.fontSize, !tst.bold, tst.italic);
        };
        m_bottomLayout->addWidget(boldBtn);

        auto* italicBtn = new CapsuleToggleIconBtn(QStringLiteral("italic"), tst.italic, m_dark,
                                                   QStringLiteral("Cursiva"), m_bottomCard);
        italicBtn->onClicked = [this, tst] {
            if (m_canvas)
                m_canvas->setInlineTextStyle(tst.fontFamilyIndex, tst.fontSize, tst.bold, !tst.italic);
        };
        m_bottomLayout->addWidget(italicBtn);

        if (!isEditingText) {
            makeSep(m_bottomLayout, m_bottomCard);
            addDupAndDel(m_bottomLayout, m_bottomCard);
        }
    } else {
        // Selección de lazo / trazos / múltiple
        if (elemCount > 1) {
            auto* cntLbl = new QLabel(QStringLiteral("%1 elementos").arg(elemCount), m_bottomCard);
            cntLbl->setFont(editorFont(12.0, QFont::Medium));
            cntLbl->setStyleSheet(QStringLiteral("color: %1; padding: 0 8px;").arg(m_pal.muted.name()));
            m_bottomLayout->addWidget(cntLbl);
        }
        if (st.color.has_value() || st.width.has_value()) {
            addColorAndWedge(m_bottomLayout, m_bottomCard, true);
            makeSep(m_bottomLayout, m_bottomCard);
        }
        if (isStrokes) {
            auto* textBtn = new CapsuleVariantChip(
                QStringLiteral("Pasar a texto"), false, m_dark,
                [](QPainter& p, const QRectF& r, const QColor& c) {
                    paintUiIcon(&p, r, QStringLiteral("text"), c, QStringLiteral("tools"));
                },
                m_bottomCard);
            textBtn->setToolTip(QStringLiteral("Reconocer letra manuscrita y convertir a texto editable"));
            textBtn->onClicked = [this] {
                if (m_canvas) m_canvas->convertSelectionToText();
            };
            m_bottomLayout->addWidget(textBtn);

            auto* latexBtn = new CapsuleVariantChip(
                QStringLiteral("Pasar a LaTeX"), false, m_dark,
                [](QPainter& p, const QRectF& r, const QColor& c) {
                    paintUiIcon(&p, r, QStringLiteral("shp-radical"), c, QStringLiteral("editor"));
                },
                m_bottomCard);
            latexBtn->setToolTip(QStringLiteral("Reconocer fórmula manuscrita y convertir a LaTeX vectorial"));
            latexBtn->onClicked = [this] {
                if (m_canvas) m_canvas->convertSelectionToLatex();
            };
            m_bottomLayout->addWidget(latexBtn);

            auto* bBtn = new CapsuleVariantChip(
                QStringLiteral("Embellecer y ordenar"), false, m_dark,
                [](QPainter& p, const QRectF& r, const QColor& c) {
                    paintUiIcon(&p, r, QStringLiteral("wand"), c, QStringLiteral("tools"));
                },
                m_bottomCard);
            bBtn->onClicked = [this] {
                if (m_canvas) m_canvas->straightenSelection();
            };
            m_bottomLayout->addWidget(bBtn);
            if (onPdfPage) {
                auto* noteBtn = new EditorChipButton(QStringLiteral("Crear apunte"), m_bottomCard);
                noteBtn->setToolTip(QStringLiteral("Crear marcador numerado y hoja de apuntes con esta zona del PDF"));
                noteBtn->applyEditorTheme(m_dark);
                connect(noteBtn, &EditorChipButton::clicked, this, [this] {
                    if (m_canvas) m_canvas->createNoteFromPdfRegion();
                });
                m_bottomLayout->addWidget(noteBtn);
            }
            makeSep(m_bottomLayout, m_bottomCard);
        }
        addDupAndDel(m_bottomLayout, m_bottomCard);
        addMoreButton(m_bottomLayout, m_bottomCard);
    }

    // Mostrar explícitamente todos los hijos recién creados antes de calcular sizeHint()
    // (en Qt, un hijo creado sobre un padre ya visible nace oculto y QLayout::sizeHint() lo ignora).
    auto showAllChildren = [](QHBoxLayout* lay) {
        for (int i = 0; i < lay->count(); ++i) {
            if (QWidget* w = lay->itemAt(i)->widget())
                w->show();
        }
    };
    showAllChildren(m_topLayout);
    showAllChildren(m_bottomLayout);

    m_topCard->setVisible(hasTopFloor);
    if (hasTopFloor) {
        m_topLayout->invalidate();
        m_topLayout->activate();
        m_topCard->setFixedSize(m_topLayout->sizeHint());
    }
    m_bottomLayout->invalidate();
    m_bottomLayout->activate();
    m_bottomCard->setFixedSize(m_bottomLayout->sizeHint());
    if (layout()) {
        layout()->invalidate();
        layout()->activate();
        setFixedSize(layout()->sizeHint());
    } else {
        adjustSize();
    }
    show();
    raise();
    if (!wasVisible)
        playRevealAnimation(hasTopFloor);
    emit layoutChanged();
}

// ---------------- EditorEdgeMarkCapsule ----------------

EditorEdgeMarkCapsule::EditorEdgeMarkCapsule(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas) {
    setRole(Role::ContextCapsule);
    setCornerRadius(12.0);
    hide();

    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(6, 5, 6, 5);
    row->setSpacing(3);

    struct MarkDef { const char* icon; EdgeMarkKind kind; const char* tip; };
    const MarkDef defs[8] = {
        {"mark-tick1", EdgeMarkKind::Tick1, "Rayita"},
        {"mark-tick2", EdgeMarkKind::Tick2, "Dos rayitas"},
        {"mark-parallel", EdgeMarkKind::Parallel1, "Paralelas"},
        {"mark-circle", EdgeMarkKind::Bar, "Bolita / Tope"},
        {"mark-dot", EdgeMarkKind::Divider, "Punto divisor"},
        {"mark-saw", EdgeMarkKind::Zigzag, "Serrucho"},
        {"mark-spring", EdgeMarkKind::Spring, "Resorte"},
        {"mark-wall", EdgeMarkKind::Wall, "Pared rugosa"},
    };

    for (const auto& d : defs) {
        auto* btn = new EditorIconButton(QString::fromLatin1(d.icon), QStringLiteral("editor"), this);
        btn->setFixedSize(30, 28);
        btn->setIconSizePx(15.0);
        btn->setToolTip(QString::fromUtf8(d.tip));
        const QString spec = edgeMarkLabel(d.kind);
        connect(btn, &EditorIconButton::clicked, this, [this, spec] {
            if (m_canvas)
                m_canvas->stampCongruenceMarkAt(m_worldPos, spec);
            hide();
            emit visibilityChanged();
        });
        m_markBtns.append(btn);
        row->addWidget(btn);
    }

    auto* div = new QWidget(this);
    div->setFixedSize(1, 18);
    row->addWidget(div);

    m_highlightBtn = new EditorChipButton(QStringLiteral("Resaltar tramo"), this);
    m_highlightBtn->setDotColor(m_activeColor);
    connect(m_highlightBtn, &EditorChipButton::clicked, this, [this] {
        if (m_canvas)
            m_canvas->highlightSegmentAt(m_worldPos, m_activeColor, 0);
        hide();
        emit visibilityChanged();
    });
    row->addWidget(m_highlightBtn);
    adjustSize();
}

void EditorEdgeMarkCapsule::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    for (auto* b : m_markBtns)
        b->applyEditorTheme(dark);
    if (m_highlightBtn)
        m_highlightBtn->applyEditorTheme(dark);
}

void EditorEdgeMarkCapsule::showAtWorldPoint(const QPointF& worldPos, const QColor& activeColor) {
    m_worldPos = worldPos;
    if (activeColor.isValid())
        m_activeColor = activeColor;
    if (m_highlightBtn)
        m_highlightBtn->setDotColor(m_activeColor);
    adjustSize();
    show();
    raise();
}

} // namespace finily
