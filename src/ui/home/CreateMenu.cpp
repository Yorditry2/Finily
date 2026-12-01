#include "ui/home/CreateMenu.h"

#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"

#include <QApplication>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPropertyAnimation>

#include <algorithm>

namespace finily {
namespace {

// Medidas del mockup 00 (.newmenu): 262 px, padding 5, filas de 46.
constexpr int kMenuWidth = 262;
constexpr int kPad = 5;
constexpr int kRowHeight = 46;
constexpr int kSepGap = 9;
constexpr int kRowStaggerMs = 18;
constexpr int kOpenTotalMs = tokens::motion::Base + 6 * kRowStaggerMs; // 6 filas + 1 separador = 308 ms

QFont menuFont(qreal px, QFont::Weight weight) {
    QFont f = QApplication::font();
    f.setPixelSize(qRound(px));
    f.setWeight(weight);
    return f;
}

} // namespace

CreateMenu::CreateMenu(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_StyledBackground, false);
    m_rows = {
        {QStringLiteral("pen"), QStringLiteral("Nota rápida"),
         QStringLiteral("Abre un lienzo al instante"), false},
        {QStringLiteral("board"), QStringLiteral("Pizarra infinita"),
         QStringLiteral("Lienzo sin límites"), false},
        {QStringLiteral("book"), QStringLiteral("Cuaderno"),
         QStringLiteral("Portada, hojas y plantilla"), false},
        {QStringLiteral("folder"), QStringLiteral("Carpeta"),
         QStringLiteral("Agrupa documentos"), true},
        {QStringLiteral("pdf"), QStringLiteral("Importar PDF"),
         QStringLiteral("Para anotar encima"), false},
    };
    m_anim = new QPropertyAnimation(this, "progress", this);
    connect(m_anim, &QPropertyAnimation::finished, this, [this] {
        if (!m_closing)
            return;
        m_closing = false;
        m_blurredBg = QImage();
        hide();
        emit closed();
    });
    hide();
}

void CreateMenu::setProgress(qreal p) {
    m_progress = std::clamp(p, 0.0, 1.0);
    update();
}

void CreateMenu::applyTheme(const HomePalette& pal, bool dark) {
    m_pal = pal;
    m_dark = dark;
    update();
}

void CreateMenu::openAnchoredTo(const QRect& anchorInParent, const QString& currentFolderName) {
    if (!parentWidget())
        return;
    m_anim->stop();
    m_closing = false;
    setAttribute(Qt::WA_TransparentForMouseEvents, false);

    m_rows[3].subtitle = currentFolderName.isEmpty()
        ? QStringLiteral("Agrupa documentos")
        : QStringLiteral("Subcarpeta en «%1»").arg(currentFolderName);
    if (isVisible())
        hide();
    setGeometry(parentWidget()->rect());
    updateCardGeometry(anchorInParent, true);
    m_hoveredRow = -1;
    m_pressedInside = false;
#ifdef Q_OS_ANDROID
    m_progress = 1.0;
    show();
    raise();
    setFocus(Qt::PopupFocusReason);
    update();
    return;
#endif
    m_progress = 0.0;
    show();
    raise();
    setFocus(Qt::PopupFocusReason);

    const bool reduced = tokens::reducedMotion();
    m_anim->setDuration(reduced ? tokens::motion::Reduced : kOpenTotalMs);
    // La progresión lineal permite evaluar la curva out() independientemente por fila.
    m_anim->setEasingCurve(QEasingCurve(QEasingCurve::Linear));
    m_anim->setStartValue(0.0);
    m_anim->setEndValue(1.0);
    m_anim->start();
}

void CreateMenu::reposition(const QRect& anchorInParent) {
    if (!isVisible() || !parentWidget())
        return;
    setGeometry(parentWidget()->rect());
    updateCardGeometry(anchorInParent, false);
    update();
}

void CreateMenu::closeMenu() {
    if (!isVisible() || m_closing)
        return;
#ifdef Q_OS_ANDROID
    m_anim->stop();
    m_closing = false;
    m_hoveredRow = -1;
    m_pressedInside = false;
    hide();
    emit closed();
    return;
#endif
    const bool reduced = tokens::reducedMotion();
    const qreal startP = reduced
        ? m_progress
        : tokens::motion::out().valueForProgress(std::clamp(m_progress * kOpenTotalMs / tokens::motion::Base, 0.0, 1.0));
    m_closing = true;
    m_hoveredRow = -1;
    m_pressedInside = false;
    setAttribute(Qt::WA_TransparentForMouseEvents, true);

    m_anim->stop();
    m_anim->setDuration(tokens::motion::duration(tokens::motion::Fast));
    m_anim->setEasingCurve(tokens::motion::curve(tokens::motion::in()));
    m_anim->setStartValue(startP);
    m_anim->setEndValue(0.0);
    m_anim->start();
}

void CreateMenu::updateCardGeometry(const QRect& anchorInParent, bool grabBackdrop) {
    int totalH = kPad * 2 + int(m_rows.size()) * kRowHeight;
    for (const auto& r : m_rows) {
        if (r.separatorAbove)
            totalH += kSepGap;
    }

    int x = anchorInParent.right() + 12;
    int y = anchorInParent.top() + 8;
    if (anchorInParent.height() < 60) {
        // Botón «+ Nuevo» de la cabecera: el menú cae debajo, alineado a su borde derecho.
        x = anchorInParent.right() - kMenuWidth;
        y = anchorInParent.bottom() + 8;
    } else if (x + kMenuWidth > width() - 14) {
        const int leftSide = anchorInParent.left() - kMenuWidth - 12;
        x = (leftSide >= 14) ? leftSide : std::clamp(anchorInParent.left(), 14, std::max(14, width() - kMenuWidth - 14));
        if (leftSide < 14 && anchorInParent.bottom() + 8 + totalH <= height() - 14)
            y = anchorInParent.bottom() + 8;
    }
    x = std::clamp(x, 14, std::max(14, width() - kMenuWidth - 14));
    y = std::clamp(y, 14, std::max(14, height() - totalH - 14));
    m_cardRect = QRect(x, y, kMenuWidth, totalH);

    if (grabBackdrop && parentWidget()->isVisible() && !m_cardRect.isEmpty() && !tokens::reducedMotion()) {
        m_grabbingBackdrop = true;
        const QPixmap snap = parentWidget()->grab(m_cardRect);
        m_grabbingBackdrop = false;
        m_blurredBg = blurBackdropImage(snap.toImage(), 11);
    } else if (tokens::reducedMotion()) {
        m_blurredBg = QImage();
    }
}

QRect CreateMenu::rowRect(int index) const {
    if (index < 0 || index >= m_rows.size())
        return {};
    int y = m_cardRect.top() + kPad;
    for (int i = 0; i <= index; ++i) {
        if (m_rows.at(i).separatorAbove)
            y += kSepGap;
        if (i == index)
            return QRect(m_cardRect.left() + kPad, y, kMenuWidth - kPad * 2, kRowHeight);
        y += kRowHeight;
    }
    return {};
}

int CreateMenu::rowAt(const QPoint& pos) const {
    for (int i = 0; i < m_rows.size(); ++i) {
        if (rowRect(i).contains(pos))
            return i;
    }
    return -1;
}

void CreateMenu::paintRow(QPainter& painter, int index, const tokens::Palette& tk) const {
    const auto& row = m_rows.at(index);
    const QRect rr = rowRect(index);
    const bool hov = (index == m_hoveredRow);
    if (hov) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(tk.hover);
        painter.drawRoundedRect(QRectF(rr), 9.0, 9.0);
    }

    // Cuadro de ícono: neutro; al pasar el cursor se invierte (acento).
    const QRect iconBox(rr.left() + 8, rr.top() + 8, 30, 30);
    painter.setPen(Qt::NoPen);
    painter.setBrush(hov ? tk.accent : tk.field);
    painter.drawRoundedRect(QRectF(iconBox), 9.0, 9.0);
    paintUiIcon(&painter, QRectF(iconBox).adjusted(7.5, 7.5, -7.5, -7.5), row.glyph,
                hov ? tk.accentFg : tk.icon);

    const int kbdW = (index == 0) ? 50 : 0;
    const int textX = iconBox.right() + 12;
    const int textW = std::max(40, rr.right() - textX - 10 - kbdW);

    const QFont tf = menuFont(12.5, QFont::DemiBold);
    painter.setFont(tf);
    painter.setPen(tk.text);
    painter.drawText(QRect(textX, rr.top() + 6, textW, 18), Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(tf).elidedText(row.title, Qt::ElideRight, textW));

    const QFont sf = menuFont(11.0, QFont::Normal);
    painter.setFont(sf);
    painter.setPen(tk.muted);
    painter.drawText(QRect(textX, rr.top() + 24, textW, 16), Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(sf).elidedText(row.subtitle, Qt::ElideRight, textW));

    if (index == 0) {
        // Atajo solo en la acción más usada.
        const QRect kb(rr.right() - 8 - 46, rr.top() + 13, 46, 20);
        painter.setPen(QPen(tk.border, 1));
        painter.setBrush(tk.field);
        painter.drawRoundedRect(QRectF(kb).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
        painter.setFont(menuFont(10.0, QFont::Medium));
        painter.setPen(tk.faint);
        painter.drawText(kb, Qt::AlignCenter, QStringLiteral("Ctrl N"));
    }
}

void CreateMenu::paintEvent(QPaintEvent*) {
    if (m_grabbingBackdrop)
        return;

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const bool reduced = tokens::reducedMotion();
    const QEasingCurve outCurve = tokens::motion::out();
    const qreal ms = m_progress * kOpenTotalMs;
    const qreal pContainer = (reduced || m_closing)
        ? m_progress
        : outCurve.valueForProgress(std::clamp(ms / tokens::motion::Base, 0.0, 1.0));

    if (!reduced) {
        const QPointF origin(m_cardRect.right(), m_cardRect.top());
        const qreal sc = m_closing ? (0.98 + 0.02 * pContainer) : (0.96 + 0.04 * pContainer);
        const qreal dy = m_closing ? 0.0 : (-4.0 * (1.0 - pContainer));
        painter.translate(origin.x(), origin.y() + dy);
        painter.scale(sc, sc);
        painter.translate(-origin);
    }
#ifndef Q_OS_ANDROID
    painter.setOpacity(pContainer);
#endif

    const tokens::Palette tk = tokens::paletteFor(m_dark);
    paintLiquidGlassPanel(painter, QRectF(m_cardRect), tokens::radius::Menu, m_blurredBg, m_pal, m_dark);

    const bool stagger = !reduced && !m_closing;
    auto slotProgress = [&](int slot) -> qreal {
        const qreal u = std::clamp((ms - slot * kRowStaggerMs) / tokens::motion::Base, 0.0, 1.0);
        return outCurve.valueForProgress(u);
    };

    int slot = 0;
    for (int i = 0; i < m_rows.size(); ++i) {
        const auto& row = m_rows.at(i);
        const QRect rr = rowRect(i);
        if (row.separatorAbove) {
            const qreal pSep = stagger ? slotProgress(slot++) : 1.0;
            painter.save();
            if (stagger) {
                painter.setOpacity(pContainer * pSep);
                painter.translate(0.0, -3.0 * (1.0 - pSep));
            }
            const int sy = rr.top() - kSepGap / 2;
            painter.fillRect(QRect(m_cardRect.left() + 11, sy, kMenuWidth - 22, 1), tk.border);
            painter.restore();
        }
        const qreal pRow = stagger ? slotProgress(slot++) : 1.0;
        painter.save();
        if (stagger) {
            painter.setOpacity(pContainer * pRow);
            painter.translate(0.0, -3.0 * (1.0 - pRow));
        }
        paintRow(painter, i, tk);
        painter.restore();
    }
}

void CreateMenu::mouseMoveEvent(QMouseEvent* event) {
    if (m_closing)
        return;
    const int next = rowAt(event->pos());
    if (next != m_hoveredRow) {
        m_hoveredRow = next;
        setCursor(next >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void CreateMenu::mousePressEvent(QMouseEvent* event) {
    if (m_closing)
        return;
    if (event->button() == Qt::LeftButton) {
        if (!m_cardRect.contains(event->pos())) {
            closeMenu();
            return;
        }
        m_pressedInside = true;
    }
}

void CreateMenu::mouseReleaseEvent(QMouseEvent* event) {
    if (m_closing || event->button() != Qt::LeftButton)
        return;
    const int idx = m_pressedInside ? rowAt(event->pos()) : -1;
    m_pressedInside = false;
    closeMenu();
    switch (idx) {
        case 0: emit quickNoteChosen(); break;
        case 1: emit boardChosen(); break;
        // Presentación oculta por ahora (simplificación 2026-11-30).
        case 2: emit notebookChosen(); break;
        case 3: emit folderChosen(); break;
        case 4: emit importPdfChosen(); break;
        default: break;
    }
}

void CreateMenu::leaveEvent(QEvent*) {
    if (m_hoveredRow != -1) {
        m_hoveredRow = -1;
        update();
    }
}

void CreateMenu::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        closeMenu();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

} // namespace finily
