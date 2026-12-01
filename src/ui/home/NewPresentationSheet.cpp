#include "ui/home/NewPresentationSheet.h"

#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"
#include "ui/home/BoardColorPopover.h"
#include "ui/home/SheetWidgets.h"

#include <QApplication>
#include <QConicalGradient>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLinearGradient>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace finily {
namespace {

constexpr int kModalW = 860, kModalH = 540, kLeftW = 360;

struct PresentationStyle {
    const char* name;
    QColor start;
    QColor end;
    ThemeId theme;
};

const std::array<PresentationStyle, 8>& presentationStyles() {
    static const std::array<PresentationStyle, 8> styles = {{
        {"Marfil Editorial", QColor("#FAF8F4"), QColor(), ThemeId::PaperLight},
        {"Blanco Tinta", QColor("#FFFFFF"), QColor(), ThemeId::PaperLight},
        {"Arena Cálida", QColor("#FDF6EC"), QColor("#F5E6D3"), ThemeId::PaperCream},
        {"Salvia Suave", QColor("#F1F7F4"), QColor("#E2EFE8"), ThemeId::PaperLight},
        {"Pizarra Academia", QColor("#132A23"), QColor(), ThemeId::GreenBoard},
        {"Grafito Nocturno", QColor("#181B22"), QColor(), ThemeId::DarkBoard},
        {"Azul Noche", QColor("#0F172A"), QColor("#1E293B"), ThemeId::DarkBoard},
        {"Crema-Ámbar", QColor("#FFFBEB"), QColor("#FEF3C7"), ThemeId::PaperCream},
    }};
    return styles;
}

const std::array<QVector<int>, 3>& initialLayoutSets() {
    static const std::array<QVector<int>, 3> sets = {{
        QVector<int>{0, 1},
        QVector<int>{0, 3, 1},
        QVector<int>{5},
    }};
    return sets;
}

const std::array<const char*, 3>& layoutSetNames() {
    static const std::array<const char*, 3> names = {{
        "Portada + Problema", "Clase completa", "En blanco 16:9",
    }};
    return names;
}

const std::array<BackgroundTemplate, 3>& slideTemplates() {
    static const std::array<BackgroundTemplate, 3> templates = {{
        BackgroundTemplate::Blank, BackgroundTemplate::Dots, BackgroundTemplate::Grid,
    }};
    return templates;
}

QFont presFont(qreal px, QFont::Weight weight) {
    QFont f = QApplication::font();
    f.setPixelSize(qRound(px));
    f.setWeight(weight);
    return f;
}

ThemeId themeForBackdropColor(const QColor& color) {
    const double lum = 0.299 * color.red() + 0.587 * color.green() + 0.114 * color.blue();
    return lum < 140.0 ? ThemeId::DarkBoard : ThemeId::PaperLight;
}

bool sameColor(const QColor& a, const QColor& b) {
    return a.isValid() == b.isValid() && (!a.isValid() || a.rgb() == b.rgb());
}

int styleIndexFor(const PageBackdrop& backdrop) {
    for (int i = 0; i < int(presentationStyles().size()); ++i) {
        const auto& style = presentationStyles().at(i);
        if (sameColor(backdrop.solidColor, style.start) && sameColor(backdrop.gradientEndColor, style.end))
            return i;
    }
    return -1;
}

int layoutSetIndex(const QVector<int>& layouts) {
    for (int i = 0; i < int(initialLayoutSets().size()); ++i) {
        if (layouts == initialLayoutSets().at(i))
            return i;
    }
    return 0;
}

QRectF boardAreaForLayout(const QRectF& slide, int layout) {
    switch (layout) {
    case 1:
        return QRectF(slide.left() + slide.width() * 0.47, slide.top() + slide.height() * 0.08,
                      slide.width() * 0.48, slide.height() * 0.84);
    case 2:
        return QRectF(slide.left() + slide.width() * 0.06, slide.top() + slide.height() * 0.28,
                      slide.width() * 0.88, slide.height() * 0.66);
    case 3:
        return QRectF(slide.left() + slide.width() * 0.53, slide.top() + slide.height() * 0.10,
                      slide.width() * 0.41, slide.height() * 0.80);
    case 5:
        return slide.adjusted(slide.width() * 0.06, slide.height() * 0.12,
                              -slide.width() * 0.06, -slide.height() * 0.08);
    default:
        return {};
    }
}

void paintBackdrop(QPainter& p, const QRectF& r, const PageBackdrop& backdrop) {
    if (backdrop.gradientEndColor.isValid()) {
        const QPointF c = r.center();
        const qreal angle = std::clamp(backdrop.gradientAngleDeg, 0.0, 360.0) * std::numbers::pi / 180.0;
        const QPointF direction(std::cos(angle), std::sin(angle));
        const qreal projection = std::abs(direction.x()) * r.width() / 2.0
                               + std::abs(direction.y()) * r.height() / 2.0;
        QLinearGradient gradient(c - direction * projection, c + direction * projection);
        gradient.setColorAt(0.0, backdrop.solidColor.isValid() ? backdrop.solidColor : Qt::white);
        gradient.setColorAt(1.0, backdrop.gradientEndColor);
        p.fillRect(r, gradient);
    } else {
        p.fillRect(r, backdrop.solidColor.isValid() ? backdrop.solidColor : Qt::white);
    }
}

void paintBoardPattern(QPainter& p, const QRectF& area, const QRectF& slide,
                       const NewDocumentSpec& spec, int layout) {
    if (spec.tpl == BackgroundTemplate::Blank)
        return;
    const QRectF board = boardAreaForLayout(slide, layout);
    if (board.isEmpty() || area.isEmpty())
        return;
    p.save();
    p.setClipRect(board);
    const QColor ink = effectiveThemeConfig(spec.theme, spec.customBackground).defaultInk;
    const qreal step = std::max(7.0, slide.width() * 0.032);
    if (spec.tpl == BackgroundTemplate::Grid) {
        QColor line = ink;
        line.setAlpha(spec.theme == ThemeId::DarkBoard || spec.theme == ThemeId::GreenBoard ? 20 : 24);
        p.setPen(QPen(line, 0.8));
        for (qreal x = board.left() + step; x < board.right(); x += step)
            p.drawLine(QPointF(x, board.top()), QPointF(x, board.bottom()));
        for (qreal y = board.top() + step; y < board.bottom(); y += step)
            p.drawLine(QPointF(board.left(), y), QPointF(board.right(), y));
    } else if (spec.tpl == BackgroundTemplate::Dots) {
        QColor dot = ink;
        dot.setAlpha(spec.theme == ThemeId::DarkBoard || spec.theme == ThemeId::GreenBoard ? 48 : 58);
        p.setPen(Qt::NoPen);
        p.setBrush(dot);
        for (qreal y = board.top() + step / 2.0; y < board.bottom(); y += step) {
            for (qreal x = board.left() + step / 2.0; x < board.right(); x += step)
                p.drawEllipse(QPointF(x, y), 0.8, 0.8);
        }
    }
    p.restore();
}

void paintAnswerKeys(QPainter& p, const QRectF& r, const QColor& ink) {
    const qreal gap = r.width() * 0.035;
    const qreal w = (r.width() - gap * 4.0) / 5.0;
    QFont f = presFont(std::max(5.0, r.height() * 0.44), QFont::DemiBold);
    p.setFont(f);
    for (int i = 0; i < 5; ++i) {
        const QRectF key(r.left() + i * (w + gap), r.top(), w, r.height());
        QColor fill = ink;
        fill.setAlpha(18);
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawRoundedRect(key, key.height() * 0.25, key.height() * 0.25);
        p.setPen(ink);
        p.drawText(key, Qt::AlignCenter, QString(QLatin1Char('A' + i)));
    }
}

void paintLayoutSketch(QPainter& p, const QRectF& r, const NewDocumentSpec& spec, int layout) {
    const ThemeConfig tc = effectiveThemeConfig(spec.theme, spec.customBackground);
    const QColor ink = tc.defaultInk;
    const bool dark = tc.isDark;
    auto bar = [&](qreal x, qreal y, qreal w, qreal h, int alpha = 145) {
        QColor color = ink;
        color.setAlpha(alpha);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRoundedRect(QRectF(r.left() + r.width() * x, r.top() + r.height() * y,
                                 r.width() * w, r.height() * h),
                          std::min(3.0, r.height() * h * 0.25), std::min(3.0, r.height() * h * 0.25));
    };
    auto card = [&](const QRectF& c) {
        QColor fill = ink;
        fill.setAlpha(dark ? 20 : 13);
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawRoundedRect(c, std::max(2.0, r.height() * 0.035), std::max(2.0, r.height() * 0.035));
    };

    if (layout == 0) {
        bar(0.08, 0.13, 0.24, 0.045, 95);
        const QString title = spec.title.isEmpty() ? QStringLiteral("Presentación") : spec.title;
        QFont f = presFont(std::max(7.0, r.height() * 0.105), QFont::DemiBold);
        p.setFont(f);
        p.setPen(ink);
        const QRectF titleRect(r.left() + r.width() * 0.08, r.top() + r.height() * 0.29,
                               r.width() * 0.80, r.height() * 0.18);
        p.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetrics(f).elidedText(title, Qt::ElideRight, qRound(titleRect.width())));
        bar(0.08, 0.52, 0.52, 0.026, 105);
        bar(0.08, 0.59, 0.40, 0.026, 80);
        bar(0.08, 0.84, 0.20, 0.018, 70);
        return;
    }

    if (layout == 1) {
        p.setFont(presFont(std::max(5.0, r.height() * 0.055), QFont::DemiBold));
        p.setPen(ink);
        p.drawText(QRectF(r.left() + r.width() * 0.06, r.top() + r.height() * 0.09,
                          r.width() * 0.35, r.height() * 0.08),
                   Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("PROBLEMA 01"));
        bar(0.06, 0.23, 0.34, 0.025);
        bar(0.06, 0.31, 0.30, 0.025, 110);
        bar(0.06, 0.39, 0.33, 0.025, 110);
        bar(0.06, 0.47, 0.23, 0.025, 90);
        paintAnswerKeys(p, QRectF(r.left() + r.width() * 0.06, r.top() + r.height() * 0.72,
                                  r.width() * 0.34, r.height() * 0.12), ink);
        return;
    }

    if (layout == 2) {
        bar(0.06, 0.08, 0.18, 0.035, 100);
        bar(0.06, 0.15, 0.55, 0.022, 120);
        paintAnswerKeys(p, QRectF(r.left() + r.width() * 0.62, r.top() + r.height() * 0.10,
                                  r.width() * 0.32, r.height() * 0.09), ink);
        return;
    }

    if (layout == 3) {
        card(QRectF(r.left() + r.width() * 0.06, r.top() + r.height() * 0.10,
                    r.width() * 0.40, r.height() * 0.80));
        bar(0.10, 0.17, 0.24, 0.045, 120);
        bar(0.10, 0.29, 0.29, 0.024, 105);
        bar(0.10, 0.36, 0.26, 0.024, 90);
        bar(0.10, 0.43, 0.28, 0.024, 90);
        bar(0.56, 0.17, 0.18, 0.04, 110);
        bar(0.56, 0.29, 0.30, 0.024, 100);
        bar(0.56, 0.36, 0.25, 0.024, 85);
        return;
    }

    if (layout == 4) {
        bar(0.24, 0.14, 0.52, 0.055, 140);
        bar(0.34, 0.25, 0.32, 0.025, 95);
        for (int i = 0; i < 3; ++i) {
            const qreal x = 0.08 + i * 0.29;
            card(QRectF(r.left() + r.width() * x, r.top() + r.height() * 0.45,
                        r.width() * 0.25, r.height() * 0.34));
            bar(x + 0.04, 0.53, 0.17, 0.028, 110);
            bar(x + 0.04, 0.62, 0.14, 0.020, 80);
        }
        return;
    }

    bar(0.07, 0.07, 0.28, 0.022, 90);
}

void paintSlide(QPainter& p, const QRectF& r, const NewDocumentSpec& spec, int layout) {
    p.save();
    QPainterPath clip;
    clip.addRoundedRect(r, std::max(3.0, r.height() * 0.055), std::max(3.0, r.height() * 0.055));
    p.setClipPath(clip);
    paintBackdrop(p, r, spec.initialBackdrop);
    paintBoardPattern(p, r, r, spec, layout);
    paintLayoutSketch(p, r, spec, layout);
    p.restore();

    const ThemeConfig tc = effectiveThemeConfig(spec.theme, spec.customBackground);
    QColor border = tc.defaultInk;
    border.setAlpha(tc.isDark ? 28 : 22);
    p.setPen(QPen(border, 0.8));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r.adjusted(0.4, 0.4, -0.4, -0.4),
                      std::max(3.0, r.height() * 0.055), std::max(3.0, r.height() * 0.055));
}

} // namespace

class PresentationPreview : public QWidget {
public:
    explicit PresentationPreview(QWidget* parent) : QWidget(parent) { setFixedHeight(246); }
    void setState(const NewDocumentSpec& spec, bool dark) {
        m_spec = spec;
        m_dark = dark;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const auto pal = tokens::paletteFor(m_dark);
        p.setPen(Qt::NoPen);
        p.setBrush(pal.neutral);
        p.drawRoundedRect(QRectF(rect()), 14, 14);

        const QVector<int> layouts = m_spec.initialSlideLayouts.isEmpty()
            ? QVector<int>{5} : m_spec.initialSlideLayouts;
        const int count = std::min(3, int(layouts.size()));
        const qreal ratio = 16.0 / 9.0;
        const qreal shiftX = count > 1 ? 15.0 : 0.0;
        const qreal shiftY = count > 1 ? 11.0 : 0.0;
        const qreal w = std::min(width() - 42.0 - shiftX, (height() - 42.0 - shiftY) * ratio);
        const qreal h = w / ratio;
        const qreal x0 = (width() - w - shiftX) / 2.0;
        const qreal y0 = (height() - h - shiftY) / 2.0;
        for (int i = count - 1; i >= 0; --i) {
            const QRectF slide(x0 + i * shiftX / std::max(1, count - 1),
                               y0 + i * shiftY / std::max(1, count - 1), w, h);
            if (i == count - 1)
                paintSoftShadow(p, slide, 8, 0.0, m_dark);
            paintSlide(p, slide, m_spec, layouts.at(i));
        }
    }

private:
    NewDocumentSpec m_spec;
    bool m_dark = false;
};

class PresentationPaletteRow : public QWidget {
    Q_OBJECT
public:
    explicit PresentationPaletteRow(QWidget* parent) : QWidget(parent) {
        setFixedHeight(34);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }
    void setCurrent(int index) { m_current = index; update(); }
    void setMoreActive(bool active) { m_moreActive = active; update(); }
    void setMoreColor(const QColor& color) { m_moreColor = color; update(); }
    void setDark(bool dark) { m_dark = dark; update(); }

signals:
    void picked(int index);
    void moreClicked();

protected:
    QRectF cellRect(int i) const {
        constexpr qreal d = 24.0;
        const qreal gap = std::max<qreal>(5.0, (width() - 16.0 - 9.0 * d) / 8.0);
        return QRectF(8.0 + i * (d + gap), (height() - d) / 2.0, d, d);
    }
    int hit(const QPointF& pos) const {
        for (int i = 0; i < 9; ++i) {
            if (cellRect(i).adjusted(-4, -4, 4, 4).contains(pos))
                return i;
        }
        return -1;
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const auto pal = tokens::paletteFor(m_dark);
        for (int i = 0; i < 8; ++i) {
            const QRectF c = cellRect(i);
            const auto& style = presentationStyles().at(i);
            if (i == m_current) {
                p.setBrush(Qt::NoBrush);
                p.setPen(QPen(pal.surface, 2.0));
                p.drawEllipse(c.adjusted(-1.2, -1.2, 1.2, 1.2));
                p.setPen(QPen(pal.accent, 1.5));
                p.drawEllipse(c.adjusted(-3.2, -3.2, 3.2, 3.2));
            }
            p.setPen(QPen(m_dark ? QColor(255, 255, 255, 45) : QColor(15, 23, 42, 34), 1.0));
            if (style.end.isValid()) {
                QLinearGradient gradient(c.topLeft(), c.bottomRight());
                gradient.setColorAt(0.0, style.start);
                gradient.setColorAt(1.0, style.end);
                p.setBrush(gradient);
            } else {
                p.setBrush(style.start);
            }
            p.drawEllipse(c.adjusted(0.5, 0.5, -0.5, -0.5));
        }

        const QRectF c = cellRect(8);
        const bool custom = m_current < 0 && m_moreColor.isValid();
        if (m_moreActive || custom) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(pal.surface, 2.0));
            p.drawEllipse(c.adjusted(-1.2, -1.2, 1.2, 1.2));
            p.setPen(QPen(pal.accent, 1.5));
            p.drawEllipse(c.adjusted(-3.2, -3.2, 3.2, 3.2));
        }
        QConicalGradient rainbow(c.center(), 90.0);
        rainbow.setColorAt(0.0 / 6.0, QColor(0xE7, 0x8F, 0xA8));
        rainbow.setColorAt(1.0 / 6.0, QColor(0xE1, 0xC0, 0xA2));
        rainbow.setColorAt(2.0 / 6.0, QColor(0xED, 0xE0, 0x9A));
        rainbow.setColorAt(3.0 / 6.0, QColor(0x92, 0xBF, 0xA9));
        rainbow.setColorAt(4.0 / 6.0, QColor(0x92, 0xB5, 0xDD));
        rainbow.setColorAt(5.0 / 6.0, QColor(0xB3, 0xA2, 0xDC));
        rainbow.setColorAt(1.0, QColor(0xE7, 0x8F, 0xA8));
        p.setPen(QPen(m_dark ? QColor(255, 255, 255, 45) : QColor(15, 23, 42, 34), 1.0));
        p.setBrush(rainbow);
        p.drawEllipse(c.adjusted(0.5, 0.5, -0.5, -0.5));
        p.setPen(Qt::NoPen);
        p.setBrush(custom ? m_moreColor : pal.surface);
        p.drawEllipse(c.adjusted(4, 4, -4, -4));
        QColor plus = pal.icon;
        if (custom)
            plus = themeForBackdropColor(m_moreColor) == ThemeId::DarkBoard
                ? QColor("#F4F4F5") : QColor("#18181B");
        paintUiIcon(&p, QRectF(c.center().x() - 5, c.center().y() - 5, 10, 10), QStringLiteral("plus"), plus);
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        const int h = hit(e->position());
        setToolTip(h < 0 || h >= 8 ? QStringLiteral("Color libre")
                                   : QString::fromUtf8(presentationStyles().at(h).name));
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        const int h = hit(e->position());
        if (h >= 0 && h < 8)
            emit picked(h);
        else if (h == 8)
            emit moreClicked();
    }

private:
    int m_current = 0;
    bool m_moreActive = false;
    QColor m_moreColor;
    bool m_dark = false;
};

class SlideLayoutPicker : public QWidget {
    Q_OBJECT
public:
    explicit SlideLayoutPicker(QWidget* parent) : QWidget(parent) {
        setFixedHeight(104);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }
    void setState(const NewDocumentSpec& spec, int current, bool dark) {
        m_spec = spec;
        m_current = current;
        m_dark = dark;
        update();
    }
    void setDark(bool dark) { m_dark = dark; update(); }

signals:
    void picked(int index);

protected:
    QRectF cellRect(int i) const {
        const qreal gap = 10.0;
        const qreal w = (width() - gap * 2.0) / 3.0;
        return QRectF(i * (w + gap), 0, w, height());
    }
    int hit(const QPointF& pos) const {
        for (int i = 0; i < 3; ++i) {
            if (cellRect(i).contains(pos))
                return i;
        }
        return -1;
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const auto pal = tokens::paletteFor(m_dark);
        for (int i = 0; i < 3; ++i) {
            const QRectF c = cellRect(i);
            const bool selected = i == m_current;
            p.save();
            if (i == m_hover && !selected)
                p.translate(0, -2);
            p.setPen(QPen(selected ? pal.accent : pal.borderPop, selected ? 1.5 : 1.0));
            p.setBrush(selected ? pal.soft : pal.neutral);
            p.drawRoundedRect(c.adjusted(0.5, 0.5, -0.5, -0.5), 11, 11);

            const auto& layouts = initialLayoutSets().at(i);
            const qreal slideW = c.width() - 34.0;
            const qreal slideH = slideW * 9.0 / 16.0;
            const qreal x0 = c.center().x() - slideW / 2.0 - 3.0;
            const qreal y0 = 9.0;
            for (int j = int(layouts.size()) - 1; j >= 0; --j) {
                const QRectF slide(x0 + j * 3.0, y0 + j * 2.5, slideW, slideH);
                paintSlide(p, slide, m_spec, layouts.at(j));
            }
            QFont f = presFont(10.5, selected ? QFont::DemiBold : QFont::Medium);
            p.setFont(f);
            p.setPen(selected ? pal.text : pal.muted);
            const QRectF label(c.left() + 5, c.bottom() - 25, c.width() - 10, 18);
            p.drawText(label, Qt::AlignCenter,
                       QFontMetrics(f).elidedText(QString::fromUtf8(layoutSetNames().at(i)),
                                                  Qt::ElideRight, qRound(label.width())));
            p.restore();
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        const int h = hit(e->position());
        if (h != m_hover) {
            m_hover = h;
            update();
        }
    }
    void leaveEvent(QEvent*) override { m_hover = -1; update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        const int h = hit(e->position());
        if (h >= 0)
            emit picked(h);
    }

private:
    NewDocumentSpec m_spec;
    int m_current = 0, m_hover = -1;
    bool m_dark = false;
};

class SlideTemplateRow : public QWidget {
    Q_OBJECT
public:
    explicit SlideTemplateRow(QWidget* parent) : QWidget(parent) {
        setFixedHeight(64);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }
    void setCurrent(BackgroundTemplate tpl) { m_current = tpl; update(); }
    void setDark(bool dark) { m_dark = dark; update(); }

signals:
    void picked(BackgroundTemplate tpl);

protected:
    QRectF cellRect(int i) const {
        const qreal gap = 8.0;
        const qreal w = (width() - gap * 2.0) / 3.0;
        return QRectF(i * (w + gap), 2, w, height() - 4);
    }
    int hit(const QPointF& pos) const {
        for (int i = 0; i < 3; ++i) {
            if (cellRect(i).contains(pos))
                return i;
        }
        return -1;
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const auto pal = tokens::paletteFor(m_dark);
        for (int i = 0; i < 3; ++i) {
            const QRectF r = cellRect(i);
            // Muestras neutras fijas: nunca se tiñen con el fondo elegido.
            p.setPen(Qt::NoPen);
            p.setBrush(QColor("#F6F6F4"));
            p.drawRoundedRect(r, 10, 10);
            p.save();
            QPainterPath clip;
            clip.addRoundedRect(r, 10, 10);
            p.setClipPath(clip);
            const qreal step = 9.0;
            if (slideTemplates().at(i) == BackgroundTemplate::Dots) {
                p.setBrush(QColor(15, 23, 42, 90));
                for (qreal y = r.top() + step / 2.0; y < r.bottom(); y += step)
                    for (qreal x = r.left() + step / 2.0; x < r.right(); x += step)
                        p.drawEllipse(QPointF(x, y), 1.0, 1.0);
            } else if (slideTemplates().at(i) == BackgroundTemplate::Grid) {
                p.setPen(QPen(QColor(15, 23, 42, 56), 1.0));
                for (qreal x = r.left() + step; x < r.right(); x += step)
                    p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
                for (qreal y = r.top() + step; y < r.bottom(); y += step)
                    p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
            }
            p.restore();
            p.setPen(QPen(QColor(15, 23, 42, m_dark ? 40 : 26), 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
            if (slideTemplates().at(i) == m_current) {
                p.setPen(QPen(pal.surface, 2.0));
                p.drawRoundedRect(r.adjusted(-1.2, -1.2, 1.2, 1.2), 11.2, 11.2);
                p.setPen(QPen(pal.accent, 1.5));
                p.drawRoundedRect(r.adjusted(-3.2, -3.2, 3.2, 3.2), 13.2, 13.2);
            }
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        static const char* names[] = {"Liso", "Puntos", "Cuadrícula"};
        const int h = hit(e->position());
        setToolTip(h >= 0 ? QString::fromUtf8(names[h]) : QString());
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        const int h = hit(e->position());
        if (h >= 0)
            emit picked(slideTemplates().at(h));
    }

private:
    BackgroundTemplate m_current = BackgroundTemplate::Dots;
    bool m_dark = false;
};

NewPresentationSheet::NewPresentationSheet(QWidget* parent)
    : GlassSheet(parent) {
    setCardWidth(kModalW);
    setHeaderVisible(false);
    setBodyMargins(0, 0, 0, 0);
    bodyLayout()->setSpacing(0);

    auto* shell = new QWidget(this);
    shell->setAttribute(Qt::WA_StyledBackground, false);
    shell->setAutoFillBackground(false);
    shell->setFixedSize(kModalW, kModalH);
    auto* row = new QHBoxLayout(shell);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    bodyLayout()->addWidget(shell);

    m_left = new QWidget(shell);
    m_left->setAttribute(Qt::WA_StyledBackground, false);
    m_left->setAutoFillBackground(false);
    m_left->setFixedWidth(kLeftW);
    auto* lc = new QVBoxLayout(m_left);
    lc->setContentsMargins(18, 18, 18, 18);
    lc->setSpacing(14);

    m_preview = new PresentationPreview(m_left);
    lc->addWidget(m_preview);
    m_nameEdit = new QLineEdit(m_left);
    m_nameEdit->setPlaceholderText(QStringLiteral("Ej. Semejanza de Triángulos"));
    m_nameEdit->setFixedHeight(34);
    connect(m_nameEdit, &QLineEdit::returnPressed, this, [this] { onConfirmed(); });
    connect(m_nameEdit, &QLineEdit::textChanged, this, [this] {
        m_spec.title = m_nameEdit->text();
        refreshState();
    });
    lc->addWidget(m_nameEdit);
    lc->addStretch(1);

    auto* chips = new QHBoxLayout();
    chips->setContentsMargins(0, 0, 0, 0);
    chips->setSpacing(6);
    m_folderChip = new InfoChip(QStringLiteral("folder"), QStringLiteral("Sin carpeta"), true, false, m_left);
    m_folderChip->setMaxWidth(168);
    m_tagChip = new InfoChip(QStringLiteral("hash"), QStringLiteral("Etiqueta"), false, true, m_left);
    m_tagChip->setMaxWidth(132);
    chips->addWidget(m_folderChip);
    chips->addWidget(m_tagChip);
    chips->addStretch(1);
    lc->addLayout(chips);

    m_cta = makeCtaButton(QStringLiteral("Crear presentación"), m_left, false);
    connect(m_cta, &QPushButton::clicked, this, [this] { onConfirmed(); });
    lc->addWidget(m_cta);
    row->addWidget(m_left);

    m_divider = new QWidget(shell);
    m_divider->setFixedWidth(1);
    row->addWidget(m_divider);

    m_right = new QWidget(shell);
    m_right->setAttribute(Qt::WA_StyledBackground, false);
    m_right->setAutoFillBackground(false);
    auto* rc = new QVBoxLayout(m_right);
    rc->setContentsMargins(24, 42, 24, 22);
    rc->setSpacing(18);

    auto* styleSec = new QVBoxLayout();
    styleSec->setSpacing(8);
    styleSec->addWidget(makeKicker(QStringLiteral("Estilo / Ambiente"), m_right, false));
    m_paletteRow = new PresentationPaletteRow(m_right);
    connect(m_paletteRow, &PresentationPaletteRow::picked, this, [this](int i) {
        if (m_colorPop && m_colorPop->isVisible())
            m_colorPop->closePopover();
        applyStyle(i);
    });
    connect(m_paletteRow, &PresentationPaletteRow::moreClicked, this, &NewPresentationSheet::openColorPopover);
    styleSec->addWidget(m_paletteRow);
    rc->addLayout(styleSec);

    auto* layoutsSec = new QVBoxLayout();
    layoutsSec->setSpacing(8);
    layoutsSec->addWidget(makeKicker(QStringLiteral("Diapositivas iniciales"), m_right, false));
    m_layoutPicker = new SlideLayoutPicker(m_right);
    connect(m_layoutPicker, &SlideLayoutPicker::picked, this, [this](int i) { selectLayout(i); });
    layoutsSec->addWidget(m_layoutPicker);
    rc->addLayout(layoutsSec);

    auto* templatesSec = new QVBoxLayout();
    templatesSec->setSpacing(8);
    templatesSec->addWidget(makeKicker(QStringLiteral("Trama en zona de pizarra"), m_right, false));
    m_templates = new SlideTemplateRow(m_right);
    connect(m_templates, &SlideTemplateRow::picked, this, [this](BackgroundTemplate tpl) {
        m_spec.tpl = tpl;
        refreshState();
    });
    templatesSec->addWidget(m_templates);
    rc->addLayout(templatesSec);
    rc->addStretch(1);
    row->addWidget(m_right, 1);

    m_closeBtn = makeModalCloseButton(m_right);
    m_closeBtn->move(kModalW - kLeftW - 1 - 40, 12);
    connect(m_closeBtn, &QPushButton::clicked, this, [this] { closeSheet(false); });
    m_closeBtn->raise();

    m_colorPop = new BoardColorPopover(parent);
    connect(m_colorPop, &BoardColorPopover::colorChanged, this, &NewPresentationSheet::applyCustomColor);
    connect(m_colorPop, &BoardColorPopover::closed, this, [this] {
        if (m_paletteRow)
            m_paletteRow->setMoreActive(false);
    });

    m_locPop = new LocationPopover(parent);
    connect(m_locPop, &LocationPopover::picked, this, [this](const QString& rel) {
        m_spec.folderRelativePath = rel;
        refreshState();
    });
    connect(m_folderChip, &InfoChip::clicked, this, [this] {
        if (!m_locPop)
            return;
        if (m_locPop->isVisible() && !m_locPop->isClosing()) {
            m_locPop->closePopover();
            return;
        }
        if (m_colorPop) m_colorPop->closePopover();
        if (m_tagPop) m_tagPop->closePopover();
        QVector<LocationEntry> entries;
        entries.append({QString(), QStringLiteral("Sin carpeta"), 0, 0});
        for (const FolderMeta& f : m_folders)
            entries.append({f.relativePath, f.name, f.depth + 1, f.colorIndex});
        m_locPop->setEntries(entries);
        m_locPop->setCurrent(m_spec.folderRelativePath);
        const QPoint tl = parentWidget() ? m_folderChip->mapTo(parentWidget(), QPoint(0, 0)) : QPoint();
        m_locPop->popup(QRect(tl, m_folderChip->size()));
    });

    m_tagPop = new TagPickPopover(parent);
    connect(m_tagPop, &TagPickPopover::selectionChanged, this, [this](const QStringList& ids) {
        m_spec.tagIds = ids;
        refreshState();
    });
    connect(m_tagPop, &TagPickPopover::newTagRequested, this, &NewPresentationSheet::tagCreateRequested);
    connect(m_tagChip, &InfoChip::clicked, this, [this] {
        if (!m_tagPop)
            return;
        if (m_tagPop->isVisible() && !m_tagPop->isClosing()) {
            m_tagPop->closePopover();
            return;
        }
        if (m_colorPop) m_colorPop->closePopover();
        if (m_locPop) m_locPop->closePopover();
        m_tagPop->setTags(m_tags);
        m_tagPop->setSelectedTags(m_spec.tagIds);
        const QPoint tl = parentWidget() ? m_tagChip->mapTo(parentWidget(), QPoint(0, 0)) : QPoint();
        m_tagPop->popup(QRect(tl, m_tagChip->size()));
    });
}

void NewPresentationSheet::setFolders(const QVector<FolderMeta>& folders) {
    m_folders = folders;
}

void NewPresentationSheet::setTags(const QVector<TagInfo>& tags) {
    m_tags = tags;
    if (m_tagPop)
        m_tagPop->setTags(tags);
    refreshState();
}

void NewPresentationSheet::closePopovers(bool immediate) {
    if (immediate) {
        if (m_colorPop) m_colorPop->hide();
        if (m_locPop) m_locPop->hide();
        if (m_tagPop) m_tagPop->hide();
        if (m_paletteRow) m_paletteRow->setMoreActive(false);
        return;
    }
    if (m_colorPop) m_colorPop->closePopover();
    if (m_locPop) m_locPop->closePopover();
    if (m_tagPop) m_tagPop->closePopover();
}

void NewPresentationSheet::openColorPopover() {
    if (!m_colorPop)
        return;
    if (m_colorPop->isVisible() && !m_colorPop->isClosing()) {
        m_colorPop->closePopover();
        return;
    }
    if (m_locPop) m_locPop->closePopover();
    if (m_tagPop) m_tagPop->closePopover();
    m_paletteRow->setMoreActive(true);
    m_colorPop->openAnchoredTo(cardRect(), m_spec.initialBackdrop.solidColor, isDarkMode());
}

void NewPresentationSheet::onClosing() {
    closePopovers(false);
}

void NewPresentationSheet::hideEvent(QHideEvent* event) {
    closePopovers(true);
    GlassSheet::hideEvent(event);
}

void NewPresentationSheet::applyDark(bool dark) {
    const auto pal = tokens::paletteFor(dark);
    m_divider->setStyleSheet(QStringLiteral("background:%1;").arg(pal.border.name(QColor::HexArgb)));
    styleModalTitleEdit(m_nameEdit, dark, 15.0);
    styleModalCloseButton(m_closeBtn, dark);
    m_paletteRow->setDark(dark);
    m_paletteRow->setMoreActive(false);
    m_layoutPicker->setDark(dark);
    m_templates->setDark(dark);
    m_folderChip->setDark(dark);
    m_tagChip->setDark(dark);
    if (m_colorPop) m_colorPop->setDark(dark);
    if (m_locPop) m_locPop->setDark(dark);
    if (m_tagPop) m_tagPop->setDark(dark);
}

void NewPresentationSheet::applyStyle(int index) {
    if (index < 0 || index >= int(presentationStyles().size()))
        return;
    const auto& style = presentationStyles().at(index);
    m_styleIndex = index;
    m_spec.theme = style.theme;
    m_spec.customBackground = style.start;
    m_spec.initialBackdrop = PageBackdrop{};
    m_spec.initialBackdrop.solidColor = style.start;
    m_spec.initialBackdrop.gradientEndColor = style.end;
    m_spec.initialBackdrop.gradientAngleDeg = 135.0;
    refreshState();
}

void NewPresentationSheet::applyCustomColor(const QColor& color) {
    if (!color.isValid())
        return;
    m_styleIndex = -1;
    m_spec.theme = themeForBackdropColor(color);
    m_spec.customBackground = color;
    m_spec.initialBackdrop = PageBackdrop{};
    m_spec.initialBackdrop.solidColor = color;
    m_spec.initialBackdrop.gradientAngleDeg = 135.0;
    refreshState();
}

void NewPresentationSheet::selectLayout(int index) {
    if (index < 0 || index >= int(initialLayoutSets().size()))
        return;
    m_layoutIndex = index;
    m_spec.initialSlideLayouts = initialLayoutSets().at(index);
    refreshState();
}

void NewPresentationSheet::openCreate(const QString& folderRelativePath, const HomePalette& pal, bool dark) {
    m_spec = NewDocumentSpec{};
    m_spec.kind = DocumentKind::Presentation;
    m_spec.format = PageFormat::Slide16x9;
    m_spec.theme = presentationStyles().at(0).theme;
    m_spec.customBackground = presentationStyles().at(0).start;
    m_spec.initialBackdrop.solidColor = presentationStyles().at(0).start;
    m_spec.initialBackdrop.gradientAngleDeg = 135.0;
    m_spec.tpl = BackgroundTemplate::Dots;
    m_spec.templateScale = 1.0;
    m_spec.cover = CoverStyle{-1, 0};
    m_spec.initialSlideLayouts = initialLayoutSets().at(0);
    m_spec.folderRelativePath = folderRelativePath;
    m_styleIndex = 0;
    m_layoutIndex = 0;

    applyDark(dark);
    m_cta->setText(QStringLiteral("Crear presentación"));
    m_nameEdit->setText(QStringLiteral("Presentación sin título"));
    openSheet(pal, dark);
    refreshState();
    m_nameEdit->setFocus();
    m_nameEdit->selectAll();
}

QString NewPresentationSheet::tagChipLabel() const {
    if (m_spec.tagIds.isEmpty())
        return QStringLiteral("Etiqueta");
    if (m_spec.tagIds.size() == 1) {
        for (const TagInfo& t : m_tags) {
            if (t.id == m_spec.tagIds.first())
                return t.name;
        }
        return QStringLiteral("1 etiqueta");
    }
    return QStringLiteral("%1 etiquetas").arg(m_spec.tagIds.size());
}

void NewPresentationSheet::refreshState() {
    m_styleIndex = styleIndexFor(m_spec.initialBackdrop);
    m_layoutIndex = layoutSetIndex(m_spec.initialSlideLayouts);
    m_paletteRow->setCurrent(m_styleIndex);
    m_paletteRow->setMoreColor(m_styleIndex < 0 ? m_spec.initialBackdrop.solidColor : QColor());
    m_layoutPicker->setState(m_spec, m_layoutIndex, isDarkMode());
    m_templates->setCurrent(m_spec.tpl);
    m_folderChip->setText(m_spec.folderRelativePath.isEmpty()
                              ? QStringLiteral("Sin carpeta")
                              : m_spec.folderRelativePath.section(QLatin1Char('/'), -1));
    m_tagChip->setDashed(m_spec.tagIds.isEmpty());
    m_tagChip->setText(tagChipLabel());
    m_preview->setState(m_spec, isDarkMode());
}

void NewPresentationSheet::onConfirmed() {
    const QString clean = LibraryStore::sanitizeBaseName(m_nameEdit->text());
    m_spec.title = clean.isEmpty() ? QStringLiteral("Presentación sin título") : clean;
    closeSheet(true);
    emit createRequested(m_spec);
}

} // namespace finily

#include "NewPresentationSheet.moc"
