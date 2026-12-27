#include "ui/Notices.h"

#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"
#include "ui/home/HomeTheme.h"

#include <QApplication>
#include <QEventLoop>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPropertyAnimation>
#include <QTimer>

#include <algorithm>

namespace finily {
namespace {

constexpr int kToastH = tokens::size::Capsule;
constexpr int kToastPad = 20;
constexpr int kToastGap = 16;    // hasta el borde de abajo
constexpr int kActionInset = 6;  // el botón sigue la curva del aviso
constexpr int kBarW = 120;
constexpr int kBarH = 4;

// Lo justo para leerlo. Nadie elige otra duración: así todos los avisos se van igual de rápido.
int toastMs(const QString& text, bool action, bool alert) {
    if (action)
        return 4000; // hay que llegar a tocarlo
    return std::clamp(700 + 30 * int(text.size()), 1200, 3000) + (alert ? 1000 : 0);
}

constexpr int kDialogPad = 24;
constexpr int kDialogEdge = 16; // de los botones al borde
constexpr int kDialogGap = 8;

QFont uiFont(int px, int weight) {
    QFont f = QApplication::font();
    f.setPixelSize(px);
    f.setWeight(QFont::Weight(weight));
    return f;
}

} // namespace

// ============================================================== Toast
Toast::Toast(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, &Toast::dismiss);
    m_anim = new QPropertyAnimation(this, "progress", this);
    connect(m_anim, &QPropertyAnimation::finished, this, [this] {
        if (std::exchange(m_closing, false))
            hide();
    });
    hide();
}

void Toast::setProgress(qreal p) {
    m_progress = std::clamp(p, 0.0, 1.0);
    update();
}

void Toast::setArea(const QRect& area) {
    m_area = area;
    if (isVisible() && !m_closing)
        place();
}

int Toast::counterWidth() const {
    return QFontMetrics(uiFont(13, QFont::Medium)).horizontalAdvance(QStringLiteral("%1 de %1").arg(m_total));
}

int Toast::actionWidth() const {
    return m_actionText.isEmpty() ? 0 : QFontMetrics(uiFont(15, QFont::DemiBold)).horizontalAdvance(m_actionText) + 28;
}

void Toast::place() {
    int w = kToastPad + QFontMetrics(uiFont(15, QFont::Medium)).horizontalAdvance(m_text) + 2;
    if (m_icon == QLatin1String("alert"))
        w += 28;
    if (m_isProgress)
        w += 16 + kBarW + 12 + counterWidth();
    w += m_actionText.isEmpty() ? kToastPad : 14 + actionWidth() + kActionInset;

    const QRect area = m_area.isValid() ? m_area : parentWidget()->rect();
    w = std::clamp(w, 120, std::max(120, std::min(area.width() - 40, 640)));
    const QRect next(area.center().x() - w / 2, area.bottom() + 1 - kToastGap - kToastH, w, kToastH);
    if (next == geometry())
        return;
    setGeometry(next);
    if (isVisible())
        emit visibilityChanged();
}

void Toast::open() {
    m_closing = false;
    m_hover = false;
    setAttribute(Qt::WA_TransparentForMouseEvents, false);
    if (!isVisible())
        m_progress = 0.0;
    place();
    show();
    raise();
    update();
    tokens::motion::run(m_anim, m_progress, true); // si ya había uno, solo cambia el texto
}

void Toast::showMessage(const QString& text, const QString& actionText, std::function<void()> action,
                        const QString& icon) {
    m_isProgress = false;
    m_icon = icon;
    m_text = text;
    m_actionText = actionText;
    m_action = std::move(action);
    open();
    m_timer->start(toastMs(text, !actionText.isEmpty(), icon == QLatin1String("alert")));
}

void Toast::showProgress(const QString& text, int done, int total, std::function<void()> onCancel) {
    const bool alreadyOpen = isVisible() && !m_closing && m_isProgress;
    m_timer->stop();
    m_isProgress = true;
    m_icon.clear();
    m_text = text;
    m_done = done;
    m_total = total;
    m_actionText = QStringLiteral("Cancelar");
    m_action = std::move(onCancel);
    if (alreadyOpen) {
        place();
        update();
    } else {
        open();
    }
}

bool Toast::hasAction() const {
    return isVisible() && !m_closing && !m_isProgress && !m_actionText.isEmpty() && bool(m_action);
}

void Toast::triggerAction() {
    if (!hasAction())
        return;
    const auto fn = std::exchange(m_action, {});
    dismiss();
    fn();
}

QRect Toast::actionRect() const {
    if (m_actionText.isEmpty())
        return {};
    return QRect(width() - kActionInset - actionWidth(), kActionInset, actionWidth(), kToastH - 2 * kActionInset);
}

void Toast::dismiss() {
    m_timer->stop();
    if (!isVisible()) { // se venció con su pantalla oculta: que no reaparezca al volver
        m_closing = false;
        m_anim->stop();
        hide();
        return;
    }
    if (m_closing)
        return;
    m_closing = true;
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    tokens::motion::run(m_anim, m_progress, false);
}

void Toast::applyTheme(bool dark) {
    m_dark = dark;
    update();
}

void Toast::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const SheetColors c = sheetColors(m_dark);
    tokens::motion::applyEntry(p, m_progress, QPointF(width() / 2.0, height()));
    paintSheetPanel(p, QRectF(rect()), kToastH / 2.0, c.menu, m_dark);

    int x = kToastPad;
    if (m_icon == QLatin1String("alert")) {
        paintUiIcon(&p, QRectF(x - 2, height() / 2.0 - 10, 20, 20), m_icon, c.danger);
        x += 26;
    }
    int right = m_actionText.isEmpty() ? width() - kToastPad : actionRect().left() - 14;

    if (m_isProgress) {
        const int counterW = counterWidth();
        p.setFont(uiFont(13, QFont::Medium));
        p.setPen(c.text2);
        p.drawText(QRect(right - counterW, 0, counterW, height()), Qt::AlignRight | Qt::AlignVCenter,
                   QStringLiteral("%1 de %2").arg(m_done).arg(m_total));
        right -= counterW + 12;
        const QRectF bar(right - kBarW, (height() - kBarH) / 2.0, kBarW, kBarH);
        p.setPen(Qt::NoPen);
        p.setBrush(c.fill2);
        p.drawRoundedRect(bar, 2, 2);
        if (m_total > 0 && m_done > 0) {
            p.setBrush(c.accent);
            p.drawRoundedRect(QRectF(bar.topLeft(), QSizeF(std::max(4.0, bar.width() * std::min(1.0, qreal(m_done) / m_total)),
                                                          bar.height())), 2, 2);
        }
        right -= kBarW + 16;
    }

    const QFont tf = uiFont(15, QFont::Medium);
    p.setFont(tf);
    p.setPen(c.text);
    const int textW = std::max(30, right - x + 2);
    p.drawText(QRect(x, 0, textW, height()), Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetrics(tf).elidedText(m_text, Qt::ElideRight, textW));

    if (!m_actionText.isEmpty()) {
        const QRect r = actionRect();
        p.setPen(Qt::NoPen);
        p.setBrush(m_hover ? c.fill2 : c.fill);
        p.drawRoundedRect(QRectF(r), r.height() / 2.0, r.height() / 2.0);
        p.setFont(uiFont(15, QFont::DemiBold));
        p.setPen(c.text);
        p.drawText(r, Qt::AlignCenter, m_actionText);
    }
}

void Toast::mouseMoveEvent(QMouseEvent* e) {
    const bool h = actionRect().contains(e->position().toPoint());
    if (h != m_hover) {
        m_hover = h;
        setCursor(h ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void Toast::leaveEvent(QEvent*) {
    if (m_hover) {
        m_hover = false;
        update();
    }
}

void Toast::mouseReleaseEvent(QMouseEvent* e) {
    if (m_closing || e->button() != Qt::LeftButton)
        return;
    const QPoint pos = e->position().toPoint();
    if (actionRect().contains(pos)) {
        const auto fn = std::exchange(m_action, {});
        dismiss();
        if (fn)
            fn();
    } else if (!m_isProgress && rect().contains(pos)) { // un toque lo quita
        dismiss();
    }
}

void Toast::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    emit visibilityChanged();
}

void Toast::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    emit visibilityChanged();
}

// ============================================================== ConfirmDialog
ConfirmDialog::ConfirmDialog(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    m_anim = new QPropertyAnimation(this, "progress", this);
    connect(m_anim, &QPropertyAnimation::finished, this, [this] {
        if (!std::exchange(m_closing, false))
            return;
        const auto fn = std::exchange(m_onConfirm, {});
        const Result result = m_result;
        hide();
        if (result == Confirmed && fn)
            fn();
        emit finished(result);
    });
    hide();
}

void ConfirmDialog::setProgress(qreal p) {
    m_progress = std::clamp(p, 0.0, 1.0);
    update();
}

void ConfirmDialog::applyTheme(bool dark) {
    m_dark = dark;
    update();
}

void ConfirmDialog::open(const QString& title, const QString& body, bool danger) {
    m_anim->stop();
    m_closing = false;
    m_result = Cancelled;
    setAttribute(Qt::WA_TransparentForMouseEvents, false);
    m_danger = danger;
    m_title = title;
    m_body = body;
    m_hover = -1;
    if (parentWidget())
        setGeometry(parentWidget()->rect());
    m_progress = 0.0;
    show();
    raise();
    setFocus(Qt::PopupFocusReason);
    tokens::motion::run(m_anim, 0.0, true);
}

void ConfirmDialog::ask(const QString& title, const QString& body, const QString& confirmText,
                        std::function<void()> onConfirm, bool danger) {
    m_buttons = {{QStringLiteral("Cancelar"), Cancelled}, {confirmText, Confirmed}};
    m_onConfirm = std::move(onConfirm);
    open(title, body, danger);
}

ConfirmDialog::Result ConfirmDialog::exec(const QString& title, const QString& body, const QString& confirmText,
                                          bool danger, const QString& alternative) {
    m_buttons = {{QStringLiteral("Cancelar"), Cancelled}};
    if (!alternative.isEmpty())
        m_buttons.append({alternative, Alternative});
    m_buttons.append({confirmText, Confirmed});
    m_onConfirm = {};
    open(title, body, danger);

    Result result = Cancelled;
    QEventLoop loop;
    connect(this, &ConfirmDialog::finished, &loop, [&](int r) {
        result = Result(r);
        loop.quit();
    });
    connect(this, &QObject::destroyed, &loop, &QEventLoop::quit);
    loop.exec();
    return result;
}

int ConfirmDialog::cardWidth() const {
    return m_buttons.size() > 2 ? 372 : 300;
}

int ConfirmDialog::textHeight(const QString& text, const QFont& font) const {
    return QFontMetrics(font).boundingRect(QRect(0, 0, cardWidth() - 2 * kDialogPad, 600), Qt::TextWordWrap, text).height();
}

QRect ConfirmDialog::cardRect() const {
    const int h = kDialogPad + textHeight(m_title, uiFont(16, QFont::DemiBold)) + 6
        + textHeight(m_body, uiFont(15, QFont::Normal)) + 20 + tokens::size::Capsule + kDialogEdge;
    return QRect((width() - cardWidth()) / 2, (height() - h) / 2, cardWidth(), h);
}

QRect ConfirmDialog::buttonRect(int i) const {
    const QRect c = cardRect();
    const int n = int(m_buttons.size());
    const int w = (c.width() - 2 * kDialogEdge - kDialogGap * (n - 1)) / n;
    return QRect(c.left() + kDialogEdge + i * (w + kDialogGap), c.bottom() + 1 - kDialogEdge - tokens::size::Capsule,
                 w, tokens::size::Capsule);
}

int ConfirmDialog::buttonAt(const QPoint& pos) const {
    for (int i = 0; i < m_buttons.size(); ++i)
        if (buttonRect(i).contains(pos))
            return i;
    return -1;
}

void ConfirmDialog::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const SheetColors c = sheetColors(m_dark);
    QColor scrim = c.scrim;
    scrim.setAlphaF(float(scrim.alphaF() * m_progress));
    p.fillRect(rect(), scrim);

    const QRect card = cardRect();
    tokens::motion::applyEntry(p, m_progress, QRectF(card).center());
    paintSheetPanel(p, QRectF(card), tokens::radius::Window, c.menu, m_dark);

    const QFont tf = uiFont(16, QFont::DemiBold), bf = uiFont(15, QFont::Normal);
    const int th = textHeight(m_title, tf), textW = card.width() - 2 * kDialogPad;
    p.setFont(tf);
    p.setPen(c.text);
    p.drawText(QRect(card.left() + kDialogPad, card.top() + kDialogPad, textW, th), Qt::TextWordWrap, m_title);
    p.setFont(bf);
    p.setPen(c.text2);
    p.drawText(QRect(card.left() + kDialogPad, card.top() + kDialogPad + th + 6, textW, textHeight(m_body, bf) + 2),
               Qt::TextWordWrap, m_body);

    p.setFont(uiFont(15, QFont::DemiBold));
    for (int i = 0; i < m_buttons.size(); ++i) {
        const QRectF r(buttonRect(i));
        const Result kind = m_buttons.at(i).result;
        const qreal round = r.height() / 2.0;
        p.setPen(Qt::NoPen);
        p.setBrush(kind == Confirmed ? (m_danger ? c.danger : c.accent) : c.fill);
        p.drawRoundedRect(r, round, round);
        if (m_hover == i) {
            p.setBrush(m_dark ? QColor(255, 255, 255, 18) : QColor(0, 0, 0, 14));
            p.drawRoundedRect(r, round, round);
        }
        p.setPen(kind == Confirmed ? (m_danger ? c.dangerFg : c.accentFg) : (kind == Alternative ? c.danger : c.text));
        p.drawText(r, Qt::AlignCenter, m_buttons.at(i).text);
    }
}

void ConfirmDialog::mouseMoveEvent(QMouseEvent* e) {
    const int h = buttonAt(e->position().toPoint());
    if (h != m_hover) {
        m_hover = h;
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void ConfirmDialog::mouseReleaseEvent(QMouseEvent* e) {
    if (m_closing || e->button() != Qt::LeftButton)
        return;
    const QPoint pos = e->position().toPoint();
    if (const int i = buttonAt(pos); i >= 0)
        finish(m_buttons.at(i).result);
    else if (!cardRect().contains(pos))
        finish(Cancelled);
}

void ConfirmDialog::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape)
        finish(Cancelled);
    else if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)
        finish(m_danger ? Cancelled : Confirmed); // ante la duda, Intro cancela
}

void ConfirmDialog::finish(Result result) {
    if (!isVisible() || m_closing)
        return;
    m_closing = true;
    m_result = result;
    m_hover = -1;
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    tokens::motion::run(m_anim, m_progress, false);
}

void ConfirmDialog::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    emit visibilityChanged();
}

void ConfirmDialog::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    emit visibilityChanged();
}

} // namespace finily
