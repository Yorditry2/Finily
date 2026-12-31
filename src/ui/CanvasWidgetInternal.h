#pragma once

#include "core/ShapeProtocols.h"
#include "core/Utils.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QElapsedTimer>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QTabletEvent>
#include <QTextBlock>
#include <QTextOption>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <QScrollBar>

#include <functional>

class QThreadPool;

namespace finily {

QThreadPool& ocrWorkerPool();
bool isOcrShuttingDown();
void waitForOcrTasks();

inline qint64 nowMs() {
    static const QElapsedTimer timer = [] {
        QElapsedTimer t;
        t.start();
        return t;
    }();
    return timer.elapsed();
}

class InlineTextEditor final : public QPlainTextEdit {
public:
    explicit InlineTextEditor(QWidget* parent)
        : QPlainTextEdit(parent) {
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setLineWrapMode(QPlainTextEdit::NoWrap);
        setTabChangesFocus(false);
        setMouseTracking(true);
        setAttribute(Qt::WA_InputMethodEnabled, true);
        setInputMethodHints(Qt::ImhMultiLine);
        openedClock.start();
        // El recuadro siempre es tan alto como el texto: nada se desplaza ni se esconde.
        for (QScrollBar* bar : {verticalScrollBar(), horizontalScrollBar()})
            connect(bar, &QScrollBar::valueChanged, bar, [bar] { bar->setValue(0); });
    }

    TextItem draft;
    double origFontSize = 22.0;
    int origFamilyIndex = 0;
    bool origBold = false;
    bool origItalic = false;
    QColor origColor;
    double origWrapWidth = 0.0;
    TextAlign origAlign = TextAlign::Left;
    TextListKind origListKind = TextListKind::None;
    TextEffect origEffect = TextEffect::None;
    QColor origEffectColor;
    double origLineHeight = 1.22;
    double origLetterSpacing = 0.0;
    QString origText;
    QString editingId; // id del TextItem existente que se edita (vacío si es nuevo)
    int minEditorWidth = 180;
    std::function<void(const QString&)> commit;
    std::function<void()> onClosed;
    std::function<void()> onStyleChanged;
    std::function<void()> onGeometryChanged;

    QString text() const { return toPlainText(); }
    void setText(const QString& s) { setPlainText(s); }

    double zoomFactor = 1.0;

    int wrapWidthPx() const {
        return std::clamp(int(std::ceil(std::max(20.0, draft.wrapWidth) * zoomFactor)) + 16,
                          100, 4096);
    }

    QRect wrapHandleRect() const {
        return QRect(width() - 8, height() / 2 - 18, 16, 36);
    }

    // Ancho fijo con word-wrap real mientras se escribe (DESIGN.md §7.7).
    void applyWrapMode() {
        if (draft.wrapWidth > 0.0) {
            setLineWrapMode(QPlainTextEdit::WidgetWidth);
            setWordWrapMode(QTextOption::WordWrap);
            setFixedWidth(wrapWidthPx());
        } else {
            setLineWrapMode(QPlainTextEdit::NoWrap);
            setMaximumWidth(16777215);
            setMinimumWidth(0);
        }
    }

    // Con las letras de la tableta el alto no es entero y al último renglón le faltaría un píxel.
    static double lineHeight(const QFontMetricsF& fm) {
        return tabletUi() ? std::ceil(fm.lineSpacing()) : fm.lineSpacing();
    }

    void adjustSizeToText(int minW = -1) {
        if (minW > 0)
            minEditorWidth = minW;
        const int effectiveMinW = minEditorWidth;
        const QFontMetricsF fm(font());
        if (draft.wrapWidth > 0.0) {
            const int targetWrapW = wrapWidthPx();
            if (width() != targetWrapW)
                setFixedWidth(targetWrapW);
            document()->setTextWidth(std::max(24.0, double(viewport()->width())));
            int visualLines = 0;
            for (QTextBlock blk = document()->begin(); blk.isValid(); blk = blk.next()) {
                const QTextLayout* lay = blk.layout();
                visualLines += (lay && lay->lineCount() > 0) ? lay->lineCount() : 1;
            }
            const int lineCount = std::max(1, visualLines);
            const int targetH = std::max(32, int(std::ceil(lineHeight(fm) * lineCount)) + 20);
            if (targetH != height())
                resize(width(), targetH);
            return;
        }
        QStringList lines = toPlainText().split(QLatin1Char('\n'));
        if (!preeditText.isEmpty() && !lines.isEmpty()) {
            const QTextCursor c = textCursor();
            const int blkNum = std::clamp(c.blockNumber(), 0, int(lines.size()) - 1);
            const int col = std::clamp(c.positionInBlock(), 0, int(lines[blkNum].size()));
            lines[blkNum].insert(col, preeditText);
        }
        qreal maxW = 0.0;
        for (const QString& ln : lines)
            maxW = std::max(maxW, fm.horizontalAdvance(ln));
        const int lineCount = std::max(1, int(lines.size()));
        const int targetH = std::max(32, int(std::ceil(lineHeight(fm) * lineCount)) + 20);
        const int targetW = std::max(effectiveMinW, int(std::ceil(maxW)) + 30);
        if (targetW != width() || targetH != height())
            resize(targetW, targetH);
    }

    void applyTextStyle(double zoom, const QColor& textColor) {
        zoomFactor = std::max(0.1, zoom);
        const double pxSize = std::max(10.0, draft.fontSize * zoomFactor);
        setFont(textFont(pxSize, draft.fontFamilyIndex, draft.bold, draft.italic));
        applyWrapMode();
        adjustSizeToText(180);
        applyColors(textColor);
    }

    // Sin fondo: se escribe sobre la propia hoja, con un marco fino.
    void applyColors(const QColor& textColor) {
        setStyleSheet(QStringLiteral(
            "QPlainTextEdit { background: transparent; color: %1; border: 1.5px solid %2;"
            " border-radius: 8px; padding: 3px 6px;"
            " selection-background-color: rgba(10,132,255,0.24); selection-color: %1; }")
            .arg(textColor.name(), kMarkBlue.name()));
    }

    void finish(bool accept, bool hideIme = true) {
        if (done)
            return;
        done = true;
        penTracking = false;
        QString value;
        if (accept) {
            if (auto* im = QGuiApplication::inputMethod())
                im->commit();
            value = toPlainText();
            if (!preeditText.isEmpty()) {
                value = effectivePlainText();
                preeditText.clear();
            }
        } else {
            if (auto* im = QGuiApplication::inputMethod())
                im->reset();
            preeditText.clear();
        }
        hide();
        QWidget* focus = QApplication::focusWidget();
        if (hideIme && (!focus || focus == this || focus == parentWidget())) {
            if (auto* im = QGuiApplication::inputMethod())
                im->hide();
        }
        if (accept && commit)
            commit(value);
        if (onClosed)
            onClosed();
        deleteLater();
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        QPlainTextEdit::paintEvent(event);
        if (!draft.isLatex) {
            const QRect handle = wrapHandleRect();
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing, true);
            QColor pill = draft.wrapWidth > 0.0 ? QColor(148, 163, 184, 205)
                                                : QColor(148, 163, 184, 125);
            if (wrapHandleActive || wrapHandleHovered)
                pill = kMarkBlue;
            p.setPen(Qt::NoPen);
            p.setBrush(pill);
            p.drawRoundedRect(QRectF(handle.adjusted(3, 6, -3, -6)), 4.0, 4.0);
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (!draft.isLatex && wrapHandleRect().contains(event->position().toPoint())) {
            wrapHandleActive = true;
            wrapHandleStartX = event->position().x();
            wrapStartWidth = draft.wrapWidth > 0.0
                ? draft.wrapWidth
                : std::max(40.0, (width() - 16.0) / std::max(0.1, zoomFactor));
            draft.wrapWidth = wrapStartWidth;
            applyWrapMode();
            event->accept();
            return;
        }
        QPlainTextEdit::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (wrapHandleActive) {
            const double delta = (event->position().x() - wrapHandleStartX)
                / std::max(0.1, zoomFactor);
            draft.wrapWidth = std::clamp(wrapStartWidth + delta, 40.0, 20000.0);
            adjustSizeToText(180);
            if (onStyleChanged)
                onStyleChanged();
            event->accept();
            return;
        }
        wrapHandleHovered = !draft.isLatex
            && wrapHandleRect().contains(event->position().toPoint());
        if (wrapHandleHovered)
            setCursor(Qt::SizeHorCursor);
        else
            unsetCursor();
        QPlainTextEdit::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (wrapHandleActive) {
            wrapHandleActive = false;
            event->accept();
            return;
        }
        QPlainTextEdit::mouseReleaseEvent(event);
    }

    // Clic derecho: todo el texto elegido, listo para cambiarlo o copiarlo.
    void contextMenuEvent(QContextMenuEvent* event) override {
        selectAll();
        event->accept();
    }

    bool event(QEvent* event) override {
        if (event->type() == QEvent::RequestSoftwareInputPanel) {
            if (QInputMethod* im = QGuiApplication::inputMethod(); im && im->isVisible()) {
                event->accept();
                return true;
            }
        }
        if (event->type() == QEvent::ShortcutOverride) {
            const auto* ke = static_cast<QKeyEvent*>(event);
            const auto k = ke->key();
            const bool ctrlTextEdit = ke->modifiers().testFlag(Qt::ControlModifier)
                && !ke->modifiers().testFlag(Qt::AltModifier)
                && (k == Qt::Key_C || k == Qt::Key_V || k == Qt::Key_X
                    || k == Qt::Key_A || k == Qt::Key_Z || k == Qt::Key_Y
                    || k == Qt::Key_Return || k == Qt::Key_Enter);
            const bool isAltGr = ke->modifiers().testFlag(Qt::GroupSwitchModifier)
                || (ke->modifiers().testFlag(Qt::ControlModifier)
                    && ke->modifiers().testFlag(Qt::AltModifier)
                    && !ke->text().isEmpty());
            if (k == Qt::Key_Escape || k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Tab
                || k == Qt::Key_Backspace || k == Qt::Key_Delete || ctrlTextEdit || isAltGr
                || (!ke->modifiers().testFlag(Qt::ControlModifier)
                    && !ke->modifiers().testFlag(Qt::AltModifier))) {
                event->accept();
                return true;
            }
        }
        return QPlainTextEdit::event(event);
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Escape) {
            finish(false);
            event->accept();
            return;
        }
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
            && event->modifiers().testFlag(Qt::ControlModifier)) {
            finish(true);
            event->accept();
            return;
        }
        if (event->matches(QKeySequence::Redo)) {
            redo();
            event->accept();
            return;
        }
        QPlainTextEdit::keyPressEvent(event);
        detectListPrefix();
    }

    void inputMethodEvent(QInputMethodEvent* event) override {
        preeditText = event->preeditString();
        const QSize before = size();
        QPlainTextEdit::inputMethodEvent(event);
        if (!done) {
            if (!event->commitString().isEmpty())
                detectListPrefix();
            adjustSizeToText();
            if (size() != before && onGeometryChanged)
                onGeometryChanged();
        }
    }

    void wheelEvent(QWheelEvent* event) override {
        event->accept();
    }

    void tabletEvent(QTabletEvent* event) override {
        switch (event->type()) {
        case QEvent::TabletPress:
            penTracking = true;
            if (!hasFocus())
                setFocus(Qt::MouseFocusReason);
            setTextCursor(cursorForPosition(viewport()->mapFrom(this, event->position().toPoint())));
            if (QInputMethod* im = QGuiApplication::inputMethod(); im && !im->isVisible())
                im->show();
            event->accept();
            return;
        case QEvent::TabletMove:
            if (penTracking && event->buttons().testFlag(Qt::LeftButton)) {
                QTextCursor c = textCursor();
                const QTextCursor hit =
                    cursorForPosition(viewport()->mapFrom(this, event->position().toPoint()));
                c.setPosition(hit.position(), QTextCursor::KeepAnchor);
                setTextCursor(c);
                event->accept();
                return;
            }
            event->ignore();
            return;
        case QEvent::TabletRelease:
            if (penTracking) {
                penTracking = false;
                event->accept();
                return;
            }
            // Deja pasar el release del toque de apertura hacia CanvasWidget para limpiar m_tabletTipDown/m_tabletActive.
            event->ignore();
            return;
        default:
            event->ignore();
            return;
        }
    }

    void focusOutEvent(QFocusEvent* event) override {
        QPlainTextEdit::focusOutEvent(event);
        // Ignorar pérdidas transitorias provocadas por el teclado virtual/IME o popups en Android.
        if (event->reason() == Qt::ActiveWindowFocusReason
            || event->reason() == Qt::PopupFocusReason) {
            return;
        }
        // No cerrar el editor si el foco pasa a un campo de la barra/popover (ej. #HEX de color).
        QWidget* next = QApplication::focusWidget();
        if (next) {
            if (next != this && next != parentWidget() && next->window() == window())
                return;
        } else {
            if (openedClock.isValid() && openedClock.elapsed() < 450) {
                QTimer::singleShot(0, this, [this] {
                    if (!done && isVisible() && !QApplication::focusWidget())
                        setFocus(Qt::OtherFocusReason);
                });
            }
            return;
        }
        finish(true);
    }

private:
    QString effectivePlainText() const {
        const QString base = toPlainText();
        if (preeditText.isEmpty())
            return base;
        const QTextCursor c = textCursor();
        const int start = std::clamp(std::min(c.selectionStart(), c.selectionEnd()), 0, int(base.size()));
        const int end = std::clamp(std::max(c.selectionStart(), c.selectionEnd()), start, int(base.size()));
        return base.left(start) + preeditText + base.mid(end);
    }

    // Escribir "- ", "* " o "1. " al iniciar línea activa la lista sin estorbar
    // la edición normal: se retira el prefijo tecleado y lo aplica el motor.
    void detectListPrefix() {
        if (draft.isLatex)
            return;
        QTextCursor cursor = textCursor();
        const QString line = cursor.block().text();
        TextListKind detected = TextListKind::None;
        if (line == QLatin1String("- ") || line == QLatin1String("* "))
            detected = TextListKind::Bullet;
        else if (QRegularExpression(QStringLiteral("^\\d+\\.\\s$")).match(line).hasMatch())
            detected = TextListKind::Numbered;
        if (detected == TextListKind::None || detected == draft.listKind)
            return;
        draft.listKind = detected;
        cursor.movePosition(QTextCursor::StartOfBlock);
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        cursor.insertText(QString());
        setTextCursor(cursor);
        if (onStyleChanged)
            onStyleChanged();
    }

    bool done = false;
    bool penTracking = false;
    bool wrapHandleActive = false;
    bool wrapHandleHovered = false;
    double wrapHandleStartX = 0.0;
    double wrapStartWidth = 0.0;
    QString preeditText;
    QElapsedTimer openedClock;
};

// Los ángulos de una figura elegida se dibujan con ella, encima de la hoja guardada.
inline bool isAngleAttachedTo(const ShapeItem& shape, const QSet<QString>& selectedIds) {
    return (shape.kind == ShapeKind::AngleMarker || shape.kind == ShapeKind::RightAngle)
        && !selectedIds.isEmpty()
        && std::any_of(shape.attachments.cbegin(), shape.attachments.cend(),
                       [&](const ShapeAttachment& att) { return selectedIds.contains(att.targetId); });
}

// Cinco colores fijos y, solo mientras se usa, un sexto que no estaba entre ellos.
inline void keepActiveColorInBar(ToolStrokeBank& bank) {
    constexpr int kBarColors = 5;
    if (bank.activeColorIndex >= kBarColors && bank.activeColorIndex < bank.palette.size()) {
        bank.palette[kBarColors] = bank.palette.at(bank.activeColorIndex);
        bank.activeColorIndex = kBarColors;
        bank.palette.resize(kBarColors + 1);
    } else if (bank.palette.size() > kBarColors) {
        bank.palette.resize(kBarColors);
    }
}

inline int sanitizeLaserDuration(int ms) {
    return std::clamp(qRound(ms / 1000.0), 1, 10) * 1000;
}

inline int sanitizeUiPenTip(int tip) {
    if (tip == int(PenTip::Ballpoint) || tip == int(PenTip::Fountain) || tip == int(PenTip::Calligraphy))
        return tip;
    return int(PenTip::Fountain);
}

inline bool hasPdfBackground(const QVector<ImageItem>& images) {
    return std::any_of(images.cbegin(), images.cend(), [](const ImageItem& img) {
        return img.isPdfPage && !img.rect.isEmpty();
    });
}

// Un relleno viaja con lo elegido si no está bloqueado y todo su contorno (también desbloqueado) lo está.
inline bool shadeFollows(const ShapeItem& s, const QSet<QString>& selectedIds,
                         const QVector<ShapeItem>& shapes) {
    if (s.kind != ShapeKind::ShadedRegion || s.locked || s.shadeBoundary.isEmpty()
        || selectedIds.isEmpty())
        return false;
    for (auto it = s.shadeBoundary.keyBegin(); it != s.shadeBoundary.keyEnd(); ++it) {
        if (!selectedIds.contains(*it))
            return false;
        for (const auto& candidate : shapes) {
            if (candidate.id == *it && candidate.locked)
                return false;
        }
    }
    return true;
}

inline bool isRigidlyAttachedToSelected(const ShapeItem& sh, const QSet<QString>& selectedIds) {
    if (sh.locked || selectedIds.isEmpty() || sh.attachments.isEmpty())
        return false;
    const bool attachableKind = (sh.kind == ShapeKind::AngleMarker
                                 || sh.kind == ShapeKind::RightAngle
                                 || isEdgeMark(sh)
                                 || isHighlightOverlay(sh));
    if (!attachableKind)
        return false;
    return std::all_of(sh.attachments.cbegin(), sh.attachments.cend(),
                       [&](const ShapeAttachment& att) {
                           return !att.targetId.isEmpty() && selectedIds.contains(att.targetId);
                       });
}

inline QSet<QString> effectiveSelectedShapes(const QSet<QString>& multiIds, const QString& singleId) {
    QSet<QString> out = multiIds;
    if (!singleId.isEmpty())
        out.insert(singleId);
    return out;
}

} // namespace finily
