#include "engine/PageTemplates.h"

#include "engine/UserTemplates.h"

#include <QGuiApplication>
#include <QFont>
#include <QPainter>

#include <algorithm>

namespace finily {
namespace {

// Lápiz de la lámina: medidas en unidades de la hoja, con el origen en su esquina.
class Sheet {
public:
    Sheet(QPainter& p, const QSizeF& size, const QColor& ink)
        : w(size.width()), h(size.height()), m_p(p), m_ink(ink) {
        QColor line = ink;
        line.setAlphaF(0.38f);
        m_line = QPen(line, 1.3);
        m_ink.setAlphaF(0.72f);
        m_p.setBrush(Qt::NoBrush);
        m_p.setPen(m_line);
    }

    void line(qreal x1, qreal y1, qreal x2, qreal y2) const { m_p.drawLine(QPointF(x1, y1), QPointF(x2, y2)); }
    void box(qreal x, qreal y, qreal bw, qreal bh, qreal r) const { m_p.drawRoundedRect(QRectF(x, y, bw, bh), r, r); }
    void text(qreal x, qreal y, const QString& t, int px, bool centered = false) const {
        QFont f = QGuiApplication::font();
        f.setPixelSize(px);
        f.setWeight(QFont::DemiBold);
        m_p.setFont(f);
        m_p.setPen(m_ink);
        if (centered)
            x -= QFontMetricsF(f).horizontalAdvance(t) / 2.0;
        m_p.drawText(QPointF(x, y), t);
        m_p.setPen(m_line);
    }

    const qreal w, h;

private:
    QPainter& m_p;
    QColor m_ink;
    QPen m_line;
};

const QStringList& weekDays() {
    static const QStringList days = {QStringLiteral("Lunes"), QStringLiteral("Martes"), QStringLiteral("Miércoles"),
                                     QStringLiteral("Jueves"), QStringLiteral("Viernes"), QStringLiteral("Sábado"),
                                     QStringLiteral("Domingo")};
    return days;
}

void schedule(const Sheet& s) {
    const qreal x = s.w * 0.13, y = s.h * 0.12, cw = (s.w * 0.93 - x) / 6.0, rh = (s.h * 0.94 - y) / 12.0;
    s.text(s.w * 0.07, s.h * 0.075, QStringLiteral("Horario"), 30);
    for (int i = 0; i <= 6; ++i)
        s.line(x + i * cw, y, x + i * cw, y + 12.0 * rh);
    for (int i = 0; i <= 12; ++i) {
        s.line(s.w * 0.07, y + i * rh, x + 6.0 * cw, y + i * rh);
        if (i < 12)
            s.text(s.w * 0.075, y + i * rh + 20.0, QStringLiteral("%1:00").arg(7 + i), 13);
    }
    for (int i = 0; i < 6; ++i)
        s.text(x + (i + 0.5) * cw, y - 10.0, weekDays().at(i), 14, true);
}

void weekPlan(const Sheet& s) {
    const qreal m = s.w * 0.07, g = 16.0, cw = (s.w - 2.0 * m - g) / 2.0, rh = (s.h * 0.86 - 3.0 * g) / 4.0;
    s.text(m, s.h * 0.072, QStringLiteral("Mi semana"), 30);
    for (int i = 0; i < 8; ++i) {
        const qreal x = m + (i % 2) * (cw + g), y = s.h * 0.1 + (i / 2) * (rh + g);
        s.box(x, y, cw, rh, 14.0);
        s.text(x + 16.0, y + 28.0, i < 7 ? weekDays().at(i) : QStringLiteral("Pendientes"), 16);
    }
}

void cornellNotes(const Sheet& s) {
    const qreal a = s.h * 0.13, b = s.h * 0.8;
    s.line(0, a, s.w, a);
    s.line(s.w * 0.3, a, s.w * 0.3, b);
    s.line(0, b, s.w, b);
    s.text(s.w * 0.05, s.h * 0.06, QStringLiteral("Tema"), 16);
    s.text(s.w * 0.72, s.h * 0.06, QStringLiteral("Fecha"), 16);
    s.text(s.w * 0.05, a + 28.0, QStringLiteral("Ideas"), 16);
    s.text(s.w * 0.33, a + 28.0, QStringLiteral("Apuntes"), 16);
    s.text(s.w * 0.05, b + 28.0, QStringLiteral("Resumen"), 16);
}

void classBoard(const Sheet& s) {
    s.line(s.w * 0.07, s.h * 0.1, s.w * 0.93, s.h * 0.1);
    s.text(s.w * 0.07, s.h * 0.07, QStringLiteral("Clase de"), 18);
    s.text(s.w * 0.72, s.h * 0.07, QStringLiteral("Fecha"), 18);
    s.box(s.w * 0.07, s.h * 0.125, s.w * 0.86, s.h * 0.48, 16.0);
    s.text(s.w * 0.1, s.h * 0.155, QStringLiteral("Lo que escribió el profe"), 14);
    s.text(s.w * 0.07, s.h * 0.65, QStringLiteral("Lo que entendí"), 16);
    s.text(s.w * 0.07, s.h * 0.85, QStringLiteral("Preguntar"), 16);
}

void todoList(const Sheet& s) {
    s.text(s.w * 0.09, s.h * 0.075, QStringLiteral("Pendientes"), 30);
    for (int i = 0; i < 16; ++i) {
        const qreal y = s.h * 0.12 + i * s.h * 0.052;
        s.box(s.w * 0.09, y, 24.0, 24.0, 8.0);
        s.line(s.w * 0.09 + 42.0, y + 26.0, s.w * 0.91, y + 26.0);
    }
}

void flashcards(const Sheet& s) {
    const qreal m = s.w * 0.07, g = 18.0, cw = (s.w - 2.0 * m - g) / 2.0, rh = (s.h - 2.0 * m - 3.0 * g) / 4.0;
    for (int i = 0; i < 8; ++i) {
        const qreal x = m + (i % 2) * (cw + g), y = m + (i / 2) * (rh + g);
        s.box(x, y, cw, rh, 16.0);
        s.line(x + 18.0, y + 46.0, x + cw - 18.0, y + 46.0);
    }
}

} // namespace

bool isPageTemplate(BackgroundTemplate tpl) {
    return (tpl >= BackgroundTemplate::Schedule && tpl <= kLastBackgroundTemplate) || isUserTemplate(tpl);
}

void paintPageTemplate(QPainter& painter, BackgroundTemplate tpl, const QRectF& sheet, bool darkPaper) {
    if (sheet.isEmpty() || !isPageTemplate(tpl))
        return;
    painter.save();
    painter.setClipRect(sheet, Qt::IntersectClip);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    if (isUserTemplate(tpl)) {
        // Entera y sin deformar, centrada en la hoja.
        if (const QImage image = userTemplateImage(tpl); !image.isNull()) {
            QRectF target(QPointF(), QSizeF(image.size()).scaled(sheet.size(), Qt::KeepAspectRatio));
            target.moveCenter(sheet.center());
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.drawImage(target, image);
        }
        painter.restore();
        return;
    }
    painter.translate(sheet.topLeft());
    const Sheet s(painter, sheet.size(), QColor(darkPaper ? "#F4F4F5" : "#3F3F46"));
    switch (tpl) {
    case BackgroundTemplate::Schedule: schedule(s); break;
    case BackgroundTemplate::WeekPlan: weekPlan(s); break;
    case BackgroundTemplate::CornellNotes: cornellNotes(s); break;
    case BackgroundTemplate::ClassBoard: classBoard(s); break;
    case BackgroundTemplate::TodoList: todoList(s); break;
    case BackgroundTemplate::Flashcards: flashcards(s); break;
    default: break;
    }
    painter.restore();
}

void paintPageTemplatePreview(QPainter& painter, BackgroundTemplate tpl, const QRectF& area, bool darkPaper) {
    if (area.isEmpty())
        return;
    const qreal k = std::min(area.width(), area.height()) / 794.0; // el lado corto de un A4
    painter.save();
    painter.translate(area.topLeft());
    painter.scale(k, k);
    paintPageTemplate(painter, tpl, QRectF(QPointF(), area.size() / k), darkPaper);
    painter.restore();
}

} // namespace finily
