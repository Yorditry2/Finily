#include "ui/home/GlassSheet.h"

#include "core/Utils.h"
#include "ui/Motion.h"
#include "ui/DesignTokens.h"
#include "ui/home/SheetWidgets.h"

#include <QApplication>
#include <QGraphicsEffect>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPropertyAnimation>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace finily {
namespace {

QFont sheetFont(qreal px, QFont::Weight weight) {
    QFont f = QApplication::font();
    f.setPixelSize(qRound(px));
    f.setWeight(weight);
    return f;
}

} // namespace

GlassSheet::GlassSheet(QWidget* parent)
    : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_StyledBackground, false);

    m_cardWidget = new QWidget(this);
    m_cardWidget->setAttribute(Qt::WA_StyledBackground, false);
    m_cardWidget->setAutoFillBackground(false);

    m_entry = new EntryEffect(m_cardWidget);

    auto* root = new QVBoxLayout(m_cardWidget);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Cancelar / título / acción, con el título siempre en el centro.
    auto* header = new QWidget(m_cardWidget);
    header->setFixedHeight(62);
    auto* bar = new QGridLayout(header);
    bar->setContentsMargins(12, 0, 12, 0);

    m_titleLabel = new QLabel(header);
    m_titleLabel->setObjectName(QStringLiteral("finilySheetTitle"));
    m_titleLabel->setFont(sheetFont(16, QFont::DemiBold));
    bar->addWidget(m_titleLabel, 0, 0, Qt::AlignCenter);

    const auto button = [&](const QString& name, const QString& text, Qt::Alignment side) {
        auto* b = new QToolButton(header);
        b->setObjectName(name);
        b->setText(text);
        b->setFont(sheetFont(16, QFont::DemiBold));
        b->setFixedHeight(40);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        bar->addWidget(b, 0, 0, side | Qt::AlignVCenter);
        return b;
    };
    m_cancelBtn = button(QStringLiteral("finilySheetCancel"), QStringLiteral("Cancelar"), Qt::AlignLeft);
    connect(m_cancelBtn, &QToolButton::clicked, this, [this] { closeSheet(false); });
    m_confirmBtn = button(QStringLiteral("finilySheetConfirm"), QStringLiteral("Crear"), Qt::AlignRight);
    connect(m_confirmBtn, &QToolButton::clicked, this, [this] {
        if (validateBeforeAccept())
            onConfirmed();
    });
    root->addWidget(header);

    m_bodyLayout = new QVBoxLayout();
    m_bodyLayout->setContentsMargins(22, 4, 22, 20);
    m_bodyLayout->setSpacing(9);
    root->addLayout(m_bodyLayout);

    m_anim = new QPropertyAnimation(this, "progress", this);
    connect(m_anim, &QPropertyAnimation::finished, this, [this] {
        if (!m_closing)
            return;
        m_closing = false;
        const bool accepted = m_pendingAccept;
        m_pendingAccept = false;
        hide();
        emit closed();
        if (!accepted)
            emit cancelled();
    });
    hide();
}

void GlassSheet::setConfirmEnabled(bool enabled) {
    m_confirmBtn->setEnabled(enabled);
}

void GlassSheet::configureHeader(const QString& title, const QString& confirmText) {
    if (m_titleLabel)
        m_titleLabel->setText(title);
    if (m_confirmBtn) {
        m_confirmBtn->setText(confirmText);
        m_confirmBtn->setVisible(!confirmText.isEmpty());
    }
}

void GlassSheet::setCardHeight(int height) {
    m_cardHeight = height;
}

void GlassSheet::setCardWidth(int width) {
    m_cardWidth = std::max(340, width);
}

void GlassSheet::setBodyMargins(int l, int t, int r, int b) {
    m_margins = QMargins(l, t, r, b);
    m_bodyLayout->setContentsMargins(m_margins);
}

void GlassSheet::setProgress(qreal p) {
    m_progress = std::clamp(p, 0.0, 1.0);
    m_entry->setProgress(m_progress);
    update();
}

void GlassSheet::openSheet(const HomePalette& pal, bool dark) {
    m_anim->stop();
    m_closing = false;
    m_pendingAccept = false;
    setAttribute(Qt::WA_TransparentForMouseEvents, false);

    m_pal = pal;
    m_dark = dark;
    setStyleSheet(sheetStylesheet());
    refreshSheetWidgetsTheme(m_cardWidget, dark);
    if (isVisible())
        hide();
    updateCardGeometry();
    setProgress(0.0);
    show();
    raise();

    tokens::motion::run(m_anim, 0.0, true);
}

void GlassSheet::setImeBottomInset(int px) {
    const int next = std::max(0, px);
    if (m_imeBottomPx == next)
        return;
    m_imeBottomPx = next;
    if (isVisible()) {
        updateCardGeometry();
        update();
    }
}

void GlassSheet::closeSheet(bool accepted) {
    if (!isVisible() || m_closing)
        return;
    onClosing();
    m_imeBottomPx = 0;
    m_closing = true;
    m_pendingAccept = accepted;
    setAttribute(Qt::WA_TransparentForMouseEvents, true);

    tokens::motion::run(m_anim, m_progress, false);
}

void GlassSheet::repositionOnResize() {
    if (!isVisible())
        return;
    updateCardGeometry();
    setProgress(m_progress);
}

// En la tableta las ventanas grandes ocupan todo: nada queda cortado ni apretado.
bool GlassSheet::coversScreen() const {
    return tabletUi() && m_cardWidth >= 800;
}

void GlassSheet::updateCardGeometry() {
    if (!parentWidget())
        return;
    setGeometry(parentWidget()->rect());
    if (coversScreen()) {
        const int side = std::max(0, (width() - m_cardWidth) / 2);
        const int spare = std::max(0, height() - std::max(800, m_cardHeight)); // de pie sobra alto: todo arriba
        const int bottomReserve = std::max(spare, m_imeBottomPx);
        m_bodyLayout->setContentsMargins(m_margins + QMargins(side, 0, side, bottomReserve));
        m_cardRect = rect();
        m_cardWidget->setFixedWidth(width());
        m_cardWidget->setGeometry(m_cardRect);
        return;
    }
    const int cardW = std::min(m_cardWidth, width() - 24);
    m_cardWidget->setFixedWidth(cardW);
    if (!m_cardHeight)
        m_cardWidget->adjustSize();
    const int availH = std::max(240, height() - m_imeBottomPx);
    const int cardH = std::min(m_cardHeight ? m_cardHeight : m_cardWidget->sizeHint().height(),
                               std::max(220, availH - 24));
    const int x = std::max(12, (width() - cardW) / 2);
    const int y = std::max(12, (availH - cardH) / 2);
    m_cardRect = QRect(x, y, cardW, cardH);
    m_cardWidget->setGeometry(m_cardRect);
}

QString GlassSheet::sheetStylesheet() const {
    const SheetColors c = sheetColors(m_dark);
    const auto rgba = [](const QColor& k) { return k.name(QColor::HexArgb); };
    const QColor cancelHover = m_dark ? QColor(0x36, 0x36, 0x3B) : QColor(0xE8, 0xE8, 0xED);
    // En la tableta, el botón principal es azul en todas partes; en el PC, del color del texto.
    const bool blue = tabletUi();
    const QColor confirm = blue ? c.accent : c.text, confirmText = blue ? c.accentFg : c.menu;
    const QColor confirmHover = blue ? (m_dark ? c.accent.lighter(112) : c.accent.darker(110))
                                     : (m_dark ? QColor(Qt::white) : QColor(0x2C, 0x2C, 0x2E));
    return QStringLiteral(R"(
QToolButton { font-size: 16px; font-weight: 600; }
QLabel#finilySheetTitle { color: %1; background: transparent; }
QToolButton#finilySheetCancel {
    background: %2; color: %1; border: none; border-radius: 20px; padding: 0px 18px;
}
QToolButton#finilySheetCancel:hover { background: %3; }
QToolButton#finilySheetConfirm {
    background: %8; color: %4; border: none; border-radius: 20px; padding: 0px 18px;
}
QToolButton#finilySheetConfirm:hover { background: %5; }
QToolButton#finilySheetConfirm:disabled { background: %6; color: %7; }
)")
        .arg(rgba(c.text), rgba(c.group), rgba(cancelHover),
             rgba(confirmText), rgba(confirmHover), rgba(c.fill2), rgba(c.text2), rgba(confirm));
}

void GlassSheet::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const SheetColors c = sheetColors(m_dark);
    painter.setOpacity(m_progress);
    painter.fillRect(rect(), c.scrim);
    painter.setOpacity(1.0);
    tokens::motion::applyEntry(painter, m_progress, QRectF(m_cardRect).center());
    paintSheetPanel(painter, QRectF(m_cardRect), coversScreen() ? 0.0 : tokens::radius::Window, c.menu, m_dark);
}

void GlassSheet::mousePressEvent(QMouseEvent* event) {
    if (m_closing)
        return;
    if (event->button() == Qt::LeftButton && !m_cardWidget->geometry().contains(event->pos()))
        closeSheet(false);
}

void GlassSheet::keyPressEvent(QKeyEvent* event) {
    if (m_closing)
        return;
    if (event->key() == Qt::Key_Escape) {
        closeSheet(false);
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

} // namespace finily
