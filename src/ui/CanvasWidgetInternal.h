#pragma once

#include "core/Utils.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QElapsedTimer>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextOption>

#include <algorithm>
#include <cmath>
#include <QScrollBar>

#include <functional>

namespace finily {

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
    QString origText;
    QString editingId; // id del TextItem existente que se edita (vacío si es nuevo)
    std::function<void(const QString&)> commit;
    std::function<void()> onClosed;
    std::function<void()> onStyleChanged;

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

    void adjustSizeToText(int minW = 180) {
        const QFontMetricsF fm(font());
        if (draft.wrapWidth > 0.0) {
            setFixedWidth(wrapWidthPx());
            document()->setTextWidth(std::max(24.0, double(viewport()->width())));
            int visualLines = 0;
            for (QTextBlock blk = document()->begin(); blk.isValid(); blk = blk.next()) {
                const QTextLayout* lay = blk.layout();
                visualLines += (lay && lay->lineCount() > 0) ? lay->lineCount() : 1;
            }
            const int lineCount = std::max(1, visualLines);
            const int targetH = std::max(32, int(std::ceil(lineHeight(fm) * lineCount)) + 20);
            resize(width(), targetH);
            return;
        }
        const QStringList lines = toPlainText().split(QLatin1Char('\n'));
        qreal maxW = 0.0;
        for (const QString& ln : lines)
            maxW = std::max(maxW, fm.horizontalAdvance(ln));
        const int lineCount = std::max(1, int(lines.size()));
        const int targetH = std::max(32, int(std::ceil(lineHeight(fm) * lineCount)) + 20);
        const int targetW = std::max(minW, int(std::ceil(maxW)) + 30);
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

    void finish(bool accept) {
        if (done)
            return;
        done = true;
        const auto value = toPlainText();
        hide();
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
        if (event->type() == QEvent::ShortcutOverride) {
            const auto* ke = static_cast<QKeyEvent*>(event);
            const auto k = ke->key();
            const bool ctrlTextEdit = ke->modifiers().testFlag(Qt::ControlModifier)
                && !ke->modifiers().testFlag(Qt::AltModifier)
                && (k == Qt::Key_C || k == Qt::Key_V || k == Qt::Key_X
                    || k == Qt::Key_A || k == Qt::Key_Z || k == Qt::Key_Y
                    || k == Qt::Key_Return || k == Qt::Key_Enter);
            if (k == Qt::Key_Escape || k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Tab
                || k == Qt::Key_Backspace || k == Qt::Key_Delete || ctrlTextEdit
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
        QPlainTextEdit::keyPressEvent(event);
        detectListPrefix();
    }

    void focusOutEvent(QFocusEvent* event) override {
        QPlainTextEdit::focusOutEvent(event);
        // No cerrar el editor si el foco pasa a un campo de la barra/popover (ej. #HEX de color).
        if (QWidget* next = QApplication::focusWidget()) {
            if (next != this && next != parentWidget() && next->window() == window())
                return;
        }
        finish(true);
    }

private:
    // Escribir "- ", "* " o "1. " al iniciar línea activa la lista sin estorbar
    // la edición normal: se retira el prefijo tecleado y lo aplica el motor.
    void detectListPrefix() {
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
    bool wrapHandleActive = false;
    bool wrapHandleHovered = false;
    double wrapHandleStartX = 0.0;
    double wrapStartWidth = 0.0;
};

// Los ángulos de una figura elegida se dibujan con ella, encima de la hoja guardada.
inline bool isAngleAttachedTo(const ShapeItem& shape, const QSet<QString>& selectedIds) {
    return (shape.kind == ShapeKind::AngleMarker || shape.kind == ShapeKind::RightAngle)
        && !selectedIds.isEmpty()
        && std::any_of(shape.attachments.cbegin(), shape.attachments.cend(),
                       [&](const ShapeAttachment& att) { return selectedIds.contains(att.targetId); });
}

} // namespace finily
