#include "ui/home/SheetWidgets.h"

#include "core/Utils.h"
#include "engine/PageTemplates.h"

#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"
#include "ui/home/LibraryObjects.h"

#include <QApplication>
#include <QFileInfo>
#include <QRegularExpression>
#include <QConicalGradient>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QHelpEvent>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace finily {
namespace {

constexpr int kPopMargin = 14;
constexpr int kLpRow = 42;
constexpr int kLpPad = 6;
constexpr int kLpW = 270;
constexpr int kLpMaxH = 348;

constexpr int kTpRow = 42;
constexpr int kTpPad = 6;
constexpr int kTpW = 270;
constexpr int kTpMaxListH = 252;
constexpr int kTpInputH = 44;

tokens::Palette pal(bool dark) { return homeTokens(dark); }

QFont appUiFont(qreal px, QFont::Weight weight = QFont::Normal) {
    QFont f = QApplication::font();
    f.setPixelSize(qRound(px));
    f.setWeight(weight);
    return f;
}

// Bajo la fila que lo abrió y alineado a su derecha; si no cabe, encima.
QPoint popoverPosForAnchor(const QRect& anchor, const QSize& cardSize, const QWidget* parent) {
    const int parentW = parent ? parent->width() : 1180;
    const int parentH = parent ? parent->height() : 720;
    const int x = std::clamp(anchor.right() - cardSize.width() - 8, 12, std::max(12, parentW - cardSize.width() - 12));
    int y = anchor.bottom() + 6;
    if (y + cardSize.height() > parentH - 12)
        y = std::max(12, anchor.top() - cardSize.height() - 6);
    return QPoint(x, y);
}

} // namespace

// ------------------------------------------------------------------ piezas iOS
namespace {
constexpr BackgroundTemplate kTileTemplates[] = {BackgroundTemplate::Blank, BackgroundTemplate::Grid,
                                                 BackgroundTemplate::Dots, BackgroundTemplate::Ruled};
constexpr qreal kGroupRadius = 18.0;
constexpr int kFormRow = 50;

// Fondo de la zona desplazable, del mismo color que la hoja.
class SheetFloor : public QWidget {
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent* e) override {
        QPainter(this).fillRect(e->rect(), sheetColors(property("finilyDark").toBool()).menu);
    }
};
} // namespace

SheetPiece::SheetPiece(QWidget* parent)
    : QWidget(parent)
    , m_c(sheetColors(false)) {
    m_anim = new QVariantAnimation(this);
    m_anim->setStartValue(0.0);
    m_anim->setEndValue(1.0);
    m_anim->setDuration(tokens::motion::Slide);
    m_anim->setEasingCurve(tokens::motion::easeOut());
    connect(m_anim, &QVariantAnimation::valueChanged, this, qOverload<>(&QWidget::update));
}

void SheetPiece::setDark(bool dark) {
    m_dark = dark;
    m_c = sheetColors(dark);
    update();
}

void SheetPiece::begin(QPainter& p) const {
    p.fillRect(rect(), m_under.isValid() ? m_under : m_c.menu);
    p.setRenderHint(QPainter::Antialiasing, true);
}

void SheetPiece::paintGroup(QPainter& p) const {
    p.setPen(Qt::NoPen);
    p.setBrush(m_c.group);
    p.drawRoundedRect(QRectF(rect()), kGroupRadius, kGroupRadius);
}

void SheetPiece::slideTo(int from, int to, bool animated) {
    m_prev = from;
    m_current = to;
    m_anim->stop();
    if (animated && from != to && isVisible())
        m_anim->start();
    update();
}

qreal SheetPiece::phase() const {
    return m_anim->state() == QAbstractAnimation::Running ? m_anim->currentValue().toReal() : 1.0;
}

// ---- segmentado
SegControl::SegControl(const QStringList& labels, QWidget* parent)
    : SheetPiece(parent)
    , m_labels(labels) {
    setFixedHeight(36);
    setCursor(Qt::PointingHandCursor);
    m_prev = m_current = 0;
}

void SegControl::setLabels(const QStringList& labels) {
    m_labels = labels;
    update();
}

void SegControl::setCurrent(int index, bool animated) {
    if (index != m_current)
        slideTo(m_current, index, animated);
}

void SegControl::setActive(bool on) {
    m_active = on;
    setCursor(on ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void SegControl::paintEvent(QPaintEvent*) {
    QPainter p(this);
    begin(p);
    const qreal w = (width() - 6.0) / m_labels.size();
    const qreal r = height() / 2.0;
    p.setPen(Qt::NoPen);
    p.setBrush(m_c.fill);
    p.drawRoundedRect(QRectF(rect()), r, r);
    if (!m_active)
        p.setOpacity(0.4);
    const qreal x = m_prev < 0 ? m_current : m_prev + (m_current - m_prev) * phase();
    const QRectF knob(std::clamp(3.0 + x * w, 1.0, width() - w - 1.0), 3.0, w, height() - 6.0);
    if (m_current >= 0) {
        p.setBrush(QColor(0, 0, 0, 22));
        p.drawRoundedRect(knob.translated(0, 1.5), r - 3, r - 3);
        p.setBrush(m_c.knob);
        p.drawRoundedRect(knob, r - 3, r - 3);
    }
    for (int i = 0; i < m_labels.size(); ++i) {
        p.setFont(appUiFont(14, i == m_current ? QFont::DemiBold : QFont::Medium));
        p.setPen(i == m_current ? m_c.text : m_c.text2);
        p.drawText(QRectF(3.0 + i * w, 0, w, height()), Qt::AlignCenter, m_labels.at(i));
    }
}

void SegControl::mousePressEvent(QMouseEvent* e) {
    if (!m_active || e->button() != Qt::LeftButton)
        return;
    const int i = std::clamp(int((e->position().x() - 3.0) / ((width() - 6.0) / m_labels.size())), 0,
                             int(m_labels.size()) - 1);
    if (i == m_current)
        return;
    setCurrent(i);
    emit picked(i);
}

// ---- colores
ColorDots::ColorDots(QWidget* parent)
    : SheetPiece(parent) {
    setFixedHeight(56);
    setCursor(Qt::PointingHandCursor);
}

void ColorDots::setColors(const QVector<QColor>& colors, const QStringList& names) {
    m_colors = colors;
    m_names = names;
    update();
}

void ColorDots::setCurrent(int index, bool animated) {
    if (index != m_current)
        slideTo(m_current, index, animated);
}

void ColorDots::setMore(bool show, const QColor& custom) {
    m_showMore = show;
    m_custom = custom;
    update();
}

QRect ColorDots::moreRectIn(const QWidget* ancestor) const {
    return cell(int(m_colors.size())).toRect().translated(mapTo(ancestor, QPoint(0, 0)));
}

QRectF ColorDots::cell(int i) const {
    const qreal w = (width() - 20.0) / std::max(1, count());
    const qreal d = std::min(42.0, w);
    return QRectF(10.0 + w * (i + 0.5) - d / 2.0, (height() - d) / 2.0, d, d);
}

int ColorDots::hit(const QPointF& pos) const {
    for (int i = 0; i < count(); ++i)
        if (cell(i).adjusted(-3, -8, 3, 8).contains(pos))
            return i;
    return -1;
}

void ColorDots::paintEvent(QPaintEvent*) {
    QPainter p(this);
    begin(p);
    paintGroup(p);
    const qreal t = phase();
    const int more = int(m_colors.size());
    const int cur = m_current < 0 ? more : m_current;
    const int prev = m_prev < 0 ? more : m_prev;
    for (int i = 0; i < count(); ++i) {
        const QRectF c = cell(i);
        const qreal on = i == cur ? t : (i == prev ? 1.0 - t : 0.0);
        const bool libre = i == more;
        const QColor color = libre ? m_custom : m_colors.at(i);
        const qreal d = 28.0 - 5.6 * on;
        const QRectF dot(c.center().x() - d / 2.0, c.center().y() - d / 2.0, d, d);
        if (on > 0.01) {
            // El color casi igual al grupo lleva aro gris para que se note.
            const int away = std::abs(qGray(color.rgb()) - qGray(m_c.group.rgb()));
            QColor ring = !color.isValid() || away < 40 ? m_c.text2 : color;
            ring.setAlphaF(float(std::clamp(on, 0.0, 1.0)));
            const qreal inset = (c.width() - 30.0) / 2.0 + 4.0 * (1.0 - on);
            p.setPen(QPen(ring, 2.0));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(c.adjusted(inset, inset, -inset, -inset));
        }
        if (libre && !tabletUi()) {
            QConicalGradient wheel(dot.center(), 90.0);
            for (int k = 0; k <= 6; ++k)
                wheel.setColorAt(k / 6.0, QColor::fromHsvF(float((k % 6) / 6.0), 0.58f, 0.97f));
            p.setPen(Qt::NoPen);
            p.setBrush(color.isValid() ? QBrush(color) : QBrush(wheel));
            p.drawEllipse(dot);
            continue;
        }
        if (libre) {
            p.setPen(QPen(m_c.text3, 1.0));
            p.setBrush(color.isValid() ? QBrush(color) : Qt::NoBrush);
            p.drawEllipse(dot.adjusted(0.5, 0.5, -0.5, -0.5));
            if (!color.isValid())
                paintUiIcon(&p, QRectF(dot.center() - QPointF(8.0, 8.0), QSizeF(16.0, 16.0)), QStringLiteral("plus"), m_c.text2);
            continue;
        }
        const bool faint = on < 0.01 && std::abs(qGray(color.rgb()) - qGray(m_c.group.rgb())) < 40;
        p.setPen(QPen(faint ? m_c.text2 : m_dark ? QColor(255, 255, 255, 50) : QColor(0, 0, 0, 30), 1.0));
        p.setBrush(color);
        p.drawEllipse(dot.adjusted(0.5, 0.5, -0.5, -0.5));
    }
}

void ColorDots::mousePressEvent(QMouseEvent* e) {
    const int i = e->button() == Qt::LeftButton ? hit(e->position()) : -1;
    if (i < 0)
        return;
    if (i == m_colors.size())
        emit moreClicked();
    else
        emit picked(i);
}

bool ColorDots::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        const int i = hit(static_cast<QHelpEvent*>(e)->pos());
        setToolTip(i == m_colors.size() && i >= 0 ? QStringLiteral("Otro color") : m_names.value(i));
    }
    return SheetPiece::event(e);
}

// ---- símbolos
SymbolDots::SymbolDots(const QStringList& icons, int columns, int width, QWidget* parent)
    : SheetPiece(parent)
    , m_icons(icons)
    , m_cols(columns) {
    setFixedWidth(width);
    const int rows = (int(icons.size()) + columns - 1) / columns;
    setFixedHeight(16 + rows * 42 + (rows - 1) * 4);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
}

void SymbolDots::setCurrent(int index, bool animated) {
    if (index != m_current)
        slideTo(m_current, index, animated);
}

QRectF SymbolDots::cell(int i) const {
    const qreal w = (width() - 20.0 + 4.0) / m_cols;
    return QRectF(10.0 + (i % m_cols) * w + (w - 4.0 - 42.0) / 2.0, 8.0 + (i / m_cols) * 46.0, 42.0, 42.0);
}

int SymbolDots::hit(const QPointF& pos) const {
    for (int i = 0; i < m_icons.size(); ++i)
        if (cell(i).contains(pos))
            return i;
    return -1;
}

void SymbolDots::paintEvent(QPaintEvent*) {
    QPainter p(this);
    begin(p);
    paintGroup(p);
    const qreal t = phase();
    for (int i = 0; i < m_icons.size(); ++i) {
        const QRectF c = cell(i);
        const qreal on = i == m_current ? t : (i == m_prev ? 1.0 - t : 0.0);
        p.setPen(Qt::NoPen);
        if (on > 0.01) {
            QColor a = m_c.fill2;
            a.setAlphaF(a.alphaF() * float(std::clamp(on, 0.0, 1.0)));
            const qreal in = c.width() * 0.12 * (1.0 - on);
            p.setBrush(a);
            p.drawEllipse(c.adjusted(in, in, -in, -in));
        } else if (i == m_hover) {
            p.setBrush(m_c.fill);
            p.drawEllipse(c);
        }
        const bool none = m_icons.at(i).isEmpty();
        paintUiIcon(&p, QRectF(c.center().x() - 11, c.center().y() - 11, 22, 22),
                    none ? QStringLiteral("x") : m_icons.at(i), m_c.text,
                    none ? QStringLiteral("ui") : QStringLiteral("folder"));
    }
}

void SymbolDots::mousePressEvent(QMouseEvent* e) {
    const int i = e->button() == Qt::LeftButton ? hit(e->position()) : -1;
    if (i >= 0)
        emit picked(i);
}

void SymbolDots::mouseMoveEvent(QMouseEvent* e) {
    const int h = hit(e->position());
    if (h != m_hover) {
        m_hover = h;
        update();
    }
}

void SymbolDots::leaveEvent(QEvent*) {
    m_hover = -1;
    update();
}

// ---- plantillas
TemplateTiles::TemplateTiles(int width, QWidget* parent)
    : SheetPiece(parent) {
    setFixedSize(width, qRound((width - 30.0) / 4.0 * 60.0 / 76.0));
    setCursor(Qt::PointingHandCursor);
    m_prev = m_current = 1;
}

void TemplateTiles::setCurrent(BackgroundTemplate tpl, bool animated) {
    int i = -1;
    for (int k = 0; k < 4; ++k)
        if (kTileTemplates[k] == tpl)
            i = k;
    if (i != m_current)
        slideTo(m_current, i, animated);
}

void TemplateTiles::setPaper(const QColor& paper) {
    m_paper = paper;
    update();
}

QRectF TemplateTiles::cell(int i) const {
    const qreal w = (width() - 30.0) / 4.0;
    return QRectF(i * (w + 10.0), 0.0, w, height());
}

void TemplateTiles::paintEvent(QPaintEvent*) {
    QPainter p(this);
    begin(p);
    const qreal t = phase();
    for (int i = 0; i < 4; ++i) {
        const QRectF c = cell(i);
        const qreal on = i == m_current ? t : (i == m_prev ? 1.0 - t : 0.0);
        QPainterPath shape;
        shape.addRoundedRect(c.adjusted(0.5, 0.5, -0.5, -0.5), 13, 13);
        p.fillPath(shape, m_paper);
        p.save();
        p.setClipPath(shape);
        paintPattern(p, c, kTileTemplates[i], 15.0, isDarkPaper(m_paper));
        p.restore();
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(m_dark ? QColor(255, 255, 255, 40) : QColor(0, 0, 0, 26), 1.0));
        p.drawPath(shape);
        if (on > 0.01) {
            QColor a = homeTokens(m_dark).accent;
            a.setAlphaF(float(std::clamp(on, 0.0, 1.0)));
            p.setPen(QPen(a, 3.0)); // por dentro: el control llega justo al borde de la columna
            p.drawRoundedRect(c.adjusted(1.5, 1.5, -1.5, -1.5), 12.5, 12.5);
        }
    }
}

void TemplateTiles::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton)
        return;
    for (int i = 0; i < 4; ++i)
        if (cell(i).contains(e->position()))
            emit picked(kTileTemplates[i]);
}

// ---- grupo de filas
FormGroup::FormGroup(QWidget* parent)
    : SheetPiece(parent) {
    setMouseTracking(true);
}

int FormGroup::addRow(const QString& title) {
    return addRow(title, nullptr, 0);
}

int FormGroup::addRow(const QString& title, SheetPiece* control, int controlWidth) {
    if (control) {
        control->setParent(this);
    }
    m_rows.append({title, {}, control, controlWidth});
    setFixedHeight(int(m_rows.size()) * kFormRow);
    return int(m_rows.size()) - 1;
}

void FormGroup::setValue(int row, const QString& value) {
    m_rows[row].value = value;
    update();
}

QRect FormGroup::rowRectIn(const QWidget* ancestor, int row) const {
    return QRect(mapTo(ancestor, QPoint(0, row * kFormRow)), QSize(width(), kFormRow));
}

void FormGroup::setDark(bool dark) {
    for (const Row& r : std::as_const(m_rows)) {
        if (r.control) {
            r.control->setUnder(sheetColors(dark).group);
            r.control->setDark(dark);
        }
    }
    SheetPiece::setDark(dark);
}

void FormGroup::resizeEvent(QResizeEvent*) {
    for (int i = 0; i < m_rows.size(); ++i) {
        if (QWidget* c = m_rows.at(i).control)
            c->setGeometry(width() - 16 - m_rows.at(i).controlWidth,
                           i * kFormRow + (kFormRow - c->height()) / 2, m_rows.at(i).controlWidth, c->height());
    }
}

void FormGroup::paintEvent(QPaintEvent*) {
    QPainter p(this);
    begin(p);
    paintGroup(p);
    if (m_hover >= 0) {
        QPainterPath clip;
        clip.addRoundedRect(QRectF(rect()), kGroupRadius, kGroupRadius);
        p.save();
        p.setClipPath(clip);
        p.fillRect(QRect(0, m_hover * kFormRow, width(), kFormRow), m_dark ? QColor(255, 255, 255, 12) : QColor(0, 0, 0, 9));
        p.restore();
    }
    const QFont f = appUiFont(15, QFont::Medium);
    const QFontMetrics fm(f);
    p.setFont(f);
    for (int i = 0; i < m_rows.size(); ++i) {
        const Row& r = m_rows.at(i);
        const QRect box(0, i * kFormRow, width(), kFormRow);
        if (i > 0)
            p.fillRect(QRect(16, box.top(), width() - 16, 1), m_c.sep);
        if (m_danger) {
            p.setPen(m_c.danger);
            p.drawText(box, Qt::AlignCenter, r.title);
            continue;
        }
        p.setPen(m_c.text);
        p.drawText(box.adjusted(16, 0, -16, 0), Qt::AlignVCenter | Qt::AlignLeft, r.title);
        if (r.control)
            continue;
        const int left = 16 + fm.horizontalAdvance(r.title) + 16;
        const QRect val(left, box.top(), width() - 38 - left, box.height());
        p.setPen(m_c.text2);
        p.drawText(val, Qt::AlignVCenter | Qt::AlignRight, fm.elidedText(r.value, Qt::ElideRight, val.width()));
        paintUiIcon(&p, QRectF(width() - 32, box.center().y() - 7.5, 16, 16), QStringLiteral("chevR"), m_c.text2);
    }
}

void FormGroup::mouseMoveEvent(QMouseEvent* e) {
    int h = int(e->position().y()) / kFormRow;
    if (h < 0 || h >= m_rows.size() || m_rows.at(h).control)
        h = -1;
    if (h != m_hover) {
        m_hover = h;
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void FormGroup::mouseReleaseEvent(QMouseEvent* e) {
    const int h = int(e->position().y()) / kFormRow;
    if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && h < m_rows.size() && !m_rows.at(h).control)
        emit rowClicked(h);
}

void FormGroup::leaveEvent(QEvent*) {
    m_hover = -1;
    update();
}

// ---- sueltos
bool isDarkPaper(const QColor& c) {
    return 0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue() < 140.0;
}

ThemeId themeForPaper(const QColor& c) {
    for (ThemeId id : {ThemeId::PaperLight, ThemeId::PaperCream, ThemeId::DarkBoard, ThemeId::GreenBoard})
        if (c.rgb() == getThemeConfig(id).background.rgb())
            return id;
    return isDarkPaper(c) ? ThemeId::DarkBoard : ThemeId::PaperLight;
}

QString tagSummary(const QVector<TagInfo>& tags, const QStringList& ids) {
    if (ids.isEmpty())
        return QStringLiteral("Ninguna");
    if (ids.size() > 1)
        return QStringLiteral("%1 etiquetas").arg(ids.size());
    for (const TagInfo& t : tags)
        if (t.id == ids.first())
            return t.name;
    return QStringLiteral("1 etiqueta");
}

QVector<LocationEntry> locationEntries(const QVector<FolderMeta>& folders, const QString& rootLabel) {
    QVector<LocationEntry> out{{QString(), rootLabel, 0, 0}};
    for (const FolderMeta& f : folders)
        out.append({f.relativePath, f.name, f.depth + 1, f.colorIndex});
    return out;
}

void paintPattern(QPainter& p, const QRectF& area, BackgroundTemplate tpl, qreal step, bool darkPaper) {
    if (tpl == BackgroundTemplate::Blank || step < 2.0)
        return;
    if (isPageTemplate(tpl)) {
        paintPageTemplatePreview(p, tpl, area, darkPaper);
        return;
    }
    const QColor ink = darkPaper ? QColor(255, 255, 255, 38) : QColor(40, 60, 110, 46);
    const QColor accent = darkPaper ? QColor(255, 150, 140, 110) : QColor(210, 90, 90, 110);
    const auto first = [](qreal from, qreal center, qreal gap) { // la malla queda centrada en la hoja
        return center - gap / 2.0 - std::floor((center - gap / 2.0 - from) / gap) * gap;
    };
    if (tpl == BackgroundTemplate::Dots) {
        p.setPen(Qt::NoPen);
        p.setBrush(darkPaper ? QColor(255, 255, 255, 70) : QColor(40, 60, 110, 72));
        for (qreal y = first(area.top(), area.center().y(), step); y < area.bottom(); y += step)
            for (qreal x = first(area.left(), area.center().x(), step); x < area.right(); x += step)
                p.drawEllipse(QPointF(x, y), 1.2, 1.2);
        return;
    }
    if (tpl == BackgroundTemplate::Engineering) {
        const qreal fine = std::max(4.5, step * 0.5);
        QColor soft = ink;
        soft.setAlpha(ink.alpha() / 2);
        p.setPen(QPen(soft, 0.75));
        for (qreal y = area.top(); y < area.bottom(); y += fine)
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
        for (qreal x = area.left(); x < area.right(); x += fine)
            p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        QColor major = ink;
        major.setAlpha(std::min(255, ink.alpha() * 2));
        p.setPen(QPen(major, 1.0));
        for (qreal y = area.top(); y < area.bottom(); y += fine * 5.0)
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
        for (qreal x = area.left(); x < area.right(); x += fine * 5.0)
            p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        return;
    }
    if (tpl == BackgroundTemplate::Isometric) {
        const qreal gap = std::max(10.0, step);
        const qreal dx = gap * 1.73205;
        p.setPen(QPen(ink, 0.85));
        for (qreal x = area.left(); x < area.right(); x += dx * 0.5)
            p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        for (qreal y = area.top() - area.width(); y < area.bottom() + area.width(); y += gap) {
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y + area.width() * 0.57735));
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y - area.width() * 0.57735));
        }
        return;
    }
    if (tpl == BackgroundTemplate::Cornell) {
        const qreal topY = area.top() + area.height() * 0.13;
        const qreal botY = area.top() + area.height() * 0.80;
        const qreal cueX = area.left() + area.width() * 0.30;
        const qreal gap = std::max(8.0, step * 1.05);
        p.setPen(QPen(ink, 0.85));
        for (qreal y = topY + gap; y < botY - 2.0; y += gap)
            p.drawLine(QPointF(cueX, y), QPointF(area.right(), y));
        p.setPen(QPen(accent, 1.25));
        p.drawLine(QPointF(area.left(), topY), QPointF(area.right(), topY));
        p.drawLine(QPointF(area.left(), botY), QPointF(area.right(), botY));
        p.drawLine(QPointF(cueX, topY), QPointF(cueX, botY));
        return;
    }
    if (tpl == BackgroundTemplate::TwoColumn) {
        p.setPen(QPen(ink, 0.8));
        for (qreal y = first(area.top(), area.center().y(), step); y < area.bottom(); y += step)
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
        for (qreal x = first(area.left(), area.center().x(), step); x < area.right(); x += step)
            p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        p.setPen(QPen(accent, 1.3));
        p.drawLine(QPointF(area.center().x(), area.top()), QPointF(area.center().x(), area.bottom()));
        return;
    }
    if (tpl == BackgroundTemplate::School) {
        const qreal headY = area.top() + area.height() * 0.11;
        const qreal marginX = area.left() + area.width() * 0.15;
        const qreal gap = std::max(8.0, step * 1.1);
        p.setPen(QPen(ink, 0.85));
        for (qreal y = headY + gap; y < area.bottom() - 2.0; y += gap)
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
        p.setPen(QPen(accent, 1.2));
        p.drawLine(QPointF(area.left(), headY), QPointF(area.right(), headY));
        p.drawLine(QPointF(area.left(), headY + 3.0), QPointF(area.right(), headY + 3.0));
        p.drawLine(QPointF(marginX, area.top()), QPointF(marginX, area.bottom()));
        return;
    }
    p.setPen(QPen(ink, 1.0));
    const bool grid = tpl == BackgroundTemplate::Grid;
    const qreal gap = grid ? step : step * 1.25;
    for (qreal y = first(area.top(), area.center().y(), gap); y < area.bottom(); y += gap)
        p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
    for (qreal x = first(area.left(), area.center().x(), gap); grid && x < area.right(); x += gap)
        p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
}

QLabel* makeSheetLabel(const QString& text, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setObjectName(QStringLiteral("finilySheetLabel"));
    l->setFont(appUiFont(13, QFont::DemiBold));
    l->setContentsMargins(16, 0, 0, 7);
    l->setFixedHeight(44); // 20 arriba + texto + 7 abajo
    l->setAlignment(Qt::AlignLeft | Qt::AlignBottom);
    return l;
}

QString nextUntitledName(const QString& kind) {
    static const QRegularExpression number(QStringLiteral(" sin título \\((\\d+)\\)$"));
    const QString prefix = kind + QStringLiteral(" sin título");
    int last = 0;
    for (const NotebookMeta& doc : LibraryStore::listAllNotebooksRecursive()) {
        const QString name = QFileInfo(doc.path).completeBaseName();
        if (!name.startsWith(prefix))
            continue;
        const auto m = number.match(name);
        last = std::max(last, m.hasMatch() ? m.captured(1).toInt() : 0);
    }
    return QStringLiteral("%1 (%2)").arg(prefix).arg(last + 1);
}

QLineEdit* makeSheetName(const QString& placeholder, QWidget* parent) {
    auto* e = new QLineEdit(parent);
    e->setObjectName(QStringLiteral("finilySheetName"));
    e->setPlaceholderText(placeholder);
    e->setAlignment(Qt::AlignCenter);
    e->setFixedHeight(46);
    e->setMaxLength(80);
    e->setFont(appUiFont(16, QFont::DemiBold));
    return e;
}

QScrollArea* makeSheetScroll(int width, QWidget* parent, QVBoxLayout** column) {
    auto* area = new QScrollArea(parent);
    area->verticalScrollBar()->setSingleStep(kScrollStep);
    area->setObjectName(QStringLiteral("finilySheetScroll"));
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setFixedWidth(width + 14); // la barra ocupa el margen, no el contenido
    auto* floor = new SheetFloor;
    floor->setObjectName(QStringLiteral("finilySheetFloor"));
    floor->setMaximumWidth(width);
    auto* col = new QVBoxLayout(floor);
    col->setContentsMargins(0, 0, 0, 20);
    col->setSpacing(0);
    area->setWidget(floor);
    floor->setAutoFillBackground(false);
    *column = col;
    return area;
}

// ------------------------------------------------------------------ utilidades
void refreshSheetWidgetsTheme(QWidget* root, bool dark) {
    if (!root)
        return;
    const SheetColors c = sheetColors(dark);
    const auto rgba = [](const QColor& k) { return k.name(QColor::HexArgb); };
    for (SheetPiece* piece : root->findChildren<SheetPiece*>())
        piece->setDark(dark);
    for (QWidget* w : root->findChildren<QWidget*>(QStringLiteral("finilySheetFloor")))
        w->setProperty("finilyDark", dark);
    for (QLabel* l : root->findChildren<QLabel*>(QStringLiteral("finilySheetLabel")))
        l->setStyleSheet(QStringLiteral("QLabel{color:%1;background:transparent;}").arg(rgba(c.text2)));
    for (QLineEdit* e : root->findChildren<QLineEdit*>(QStringLiteral("finilySheetName")))
        e->setStyleSheet(QStringLiteral(
            "QLineEdit{background:%1;border:2px solid transparent;border-radius:13px;color:%2;padding:0 14px;"
            "selection-background-color:rgba(10,132,255,0.24);selection-color:%2;}"
            "QLineEdit:focus{border:2px solid %4;}QLineEdit:disabled{color:%3;}")
                             .arg(rgba(c.group), rgba(c.text), rgba(c.text2), rgba(c.accent)));
    for (QScrollArea* a : root->findChildren<QScrollArea*>(QStringLiteral("finilySheetScroll")))
        a->setStyleSheet(QStringLiteral(
            "QScrollArea{background:transparent;border:none;}"
            "QScrollBar:vertical{background:transparent;width:6px;margin:0;}"
            "QScrollBar::handle:vertical{background:%1;border-radius:3px;min-height:36px;}"
            "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0px;}"
            "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:transparent;}")
                             .arg(rgba(c.fill2)));
}

// ------------------------------------------------------------------ selector de carpeta
LocationPopover::LocationPopover(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    m_anim = new QPropertyAnimation(this, "progress", this);
    connect(m_anim, &QPropertyAnimation::finished, this, [this] {
        if (!m_closing)
            return;
        m_closing = false;
        hide();
    });
    hide();
}

void LocationPopover::setProgress(qreal p) {
    m_progress = p;
    update();
}

void LocationPopover::setDark(bool d) {
    m_dark = d;
    update();
}

void LocationPopover::setCurrent(const QString& rel) {
    m_current = rel;
    update();
}

int LocationPopover::contentHeight() const {
    return int(m_entries.size()) * kLpRow + 2 * kLpPad;
}

int LocationPopover::maxScroll() const {
    return std::max(0, contentHeight() - m_cardRect.height());
}

void LocationPopover::updateCardSize() {
    const int cardH = std::clamp(contentHeight(), kLpRow + 2 * kLpPad, kLpMaxH);
    m_cardRect = QRect(kPopMargin, kPopMargin, kLpW, cardH);
    setFixedSize(kLpW + 2 * kPopMargin, cardH + 2 * kPopMargin);
    m_scrollY = std::clamp(m_scrollY, 0, maxScroll());
}

void LocationPopover::setEntries(const QVector<LocationEntry>& e) {
    m_entries = e;
    m_scrollY = 0;
    updateCardSize();
}

void LocationPopover::popup(const QRect& anchor) {
    if (!parentWidget())
        return;
    m_anim->stop();
    m_closing = false;
    setAttribute(Qt::WA_TransparentForMouseEvents, false);
    if (isVisible())
        hide();

    updateCardSize();
    const QPoint topLeft = popoverPosForAnchor(anchor, m_cardRect.size(), parentWidget());
    move(topLeft.x() - kPopMargin, topLeft.y() - kPopMargin);

    m_hover = -1;
    m_progress = 0.0;
    show();
    raise();

    tokens::motion::run(m_anim, 0.0, true);
}

void LocationPopover::closePopover() {
    if (!isVisible() || m_closing)
        return;
    m_closing = true;
    m_hover = -1;
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    tokens::motion::run(m_anim, m_progress, false);
}

int LocationPopover::hit(const QPointF& pos) const {
    if (!m_cardRect.contains(pos.toPoint()))
        return -1;
    const qreal localY = pos.y() - m_cardRect.top() - kLpPad + m_scrollY;
    const int i = int(localY / kLpRow);
    return (localY >= 0 && i >= 0 && i < m_entries.size()) ? i : -1;
}

void LocationPopover::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    tokens::motion::applyEntry(p, m_progress, QPointF(m_cardRect.center().x(), m_cardRect.top()));

    const tokens::Palette tk = pal(m_dark);
    paintSheetPanel(p, QRectF(m_cardRect), tokens::radius::Panel, sheetColors(m_dark).menu, m_dark);

    QPainterPath clip;
    clip.addRoundedRect(QRectF(m_cardRect).adjusted(1, 1, -1, -1), 19.0, 19.0);
    p.save();
    p.setClipPath(clip);

    for (int i = 0; i < m_entries.size(); ++i) {
        const LocationEntry& en = m_entries[i];
        const QRectF row(m_cardRect.left() + kLpPad,
                         m_cardRect.top() + kLpPad + i * kLpRow - m_scrollY,
                         m_cardRect.width() - 2 * kLpPad, kLpRow - 2);
        if (row.bottom() < m_cardRect.top() || row.top() > m_cardRect.bottom())
            continue;
        const bool on = en.relativePath == m_current;
        if (on || i == m_hover) {
            p.setPen(Qt::NoPen);
            p.setBrush(on ? tk.soft : tk.hover);
            p.drawRoundedRect(row, 14, 14);
        }
        const qreal x = row.left() + 8 + en.depth * 12;
        if (en.depth == 0 && en.relativePath.isEmpty()) {
            paintUiIcon(&p, QRectF(x, row.center().y() - 7, 14, 14), QStringLiteral("folder"), tk.icon);
        } else {
            const tokens::FolderColor& c = tokens::folderColor(en.colorIndex);
            p.setPen(Qt::NoPen);
            p.setBrush(c.body2);
            p.drawRoundedRect(QRectF(x + 2, row.center().y() - 4.5, 9, 9), 3, 3);
        }
        const QFont f = appUiFont(15, on ? QFont::DemiBold : QFont::Medium);
        p.setFont(f);
        p.setPen(tk.text);
        const qreal textW = std::max<qreal>(24, row.right() - x - 46);
        p.drawText(QRectF(x + 22, row.top(), textW, row.height()), Qt::AlignVCenter | Qt::AlignLeft,
                   QFontMetrics(f).elidedText(en.name, Qt::ElideRight, qRound(textW)));
        if (on)
            paintUiIcon(&p, QRectF(row.right() - 22, row.center().y() - 7, 14, 14), QStringLiteral("check"), tk.text);
    }
    p.restore();
}

void LocationPopover::mouseMoveEvent(QMouseEvent* e) {
    if (m_closing)
        return;
    const int h = hit(e->position());
    if (h != m_hover) {
        m_hover = h;
        update();
    }
}

void LocationPopover::wheelEvent(QWheelEvent* e) {
    if (maxScroll() <= 0) {
        QWidget::wheelEvent(e);
        return;
    }
    m_scrollY = std::clamp(m_scrollY - qRound(wheelScroll(*e).y()), 0, maxScroll());
    update();
    e->accept();
}

void LocationPopover::leaveEvent(QEvent*) {
    if (m_hover != -1) {
        m_hover = -1;
        update();
    }
}

void LocationPopover::mouseReleaseEvent(QMouseEvent* e) {
    if (m_closing)
        return;
    const int h = hit(e->position());
    if (h >= 0) {
        m_current = m_entries[h].relativePath;
        emit picked(m_current);
        closePopover();
    }
}

// ------------------------------------------------------------------ selector de etiquetas
TagPickPopover::TagPickPopover(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    m_newEdit = new QLineEdit(this);
    m_newEdit->setFrame(false);
    m_newEdit->setMaxLength(40);
    m_newEdit->setPlaceholderText(QStringLiteral("Nueva etiqueta"));
    m_newEdit->installEventFilter(this);

    connect(m_newEdit, &QLineEdit::returnPressed, this, [this] {
        const QString name = m_newEdit->text().trimmed();
        if (name.isEmpty())
            return;
        m_newEdit->clear();
        emit newTagRequested(name);
    });

    m_anim = new QPropertyAnimation(this, "progress", this);
    connect(m_anim, &QPropertyAnimation::finished, this, [this] {
        if (!m_closing)
            return;
        m_closing = false;
        hide();
    });

    updateInputStyle();
    updateGeometryAndInput();
    hide();
}

void TagPickPopover::setProgress(qreal p) {
    m_progress = p;
    update();
}

int TagPickPopover::totalListHeight() const {
    return m_tags.isEmpty() ? 26 : int(m_tags.size()) * kTpRow;
}

int TagPickPopover::listHeight() const {
    return std::min(totalListHeight(), kTpMaxListH);
}

int TagPickPopover::maxScroll() const {
    return std::max(0, totalListHeight() - listHeight());
}

void TagPickPopover::updateGeometryAndInput() {
    const int cardH = kTpPad + listHeight() + 1 + kTpInputH + kTpPad;
    m_cardRect = QRect(kPopMargin, kPopMargin, kTpW, cardH);
    setFixedSize(kTpW + 2 * kPopMargin, cardH + 2 * kPopMargin);
    m_scrollY = std::clamp(m_scrollY, 0, maxScroll());
    const int inputY = m_cardRect.bottom() - kTpPad - kTpInputH + 6;
    m_newEdit->setGeometry(m_cardRect.left() + kTpPad + 28, inputY,
                           m_cardRect.width() - 2 * kTpPad - 34, kTpInputH - 12);
}

void TagPickPopover::updateInputStyle() {
    const tokens::Palette tk = pal(m_dark);
    m_newEdit->setFont(appUiFont(15, QFont::Medium));
    QPalette ep = m_newEdit->palette();
    ep.setColor(QPalette::PlaceholderText, tk.faint);
    m_newEdit->setPalette(ep);
    m_newEdit->setStyleSheet(QStringLiteral(
        "QLineEdit { background: transparent; border: none; color: %1; padding: 0; }")
        .arg(tk.text.name()));
}

void TagPickPopover::setTags(const QVector<TagInfo>& tags) {
    m_tags = tags;
    updateGeometryAndInput();
    if (isVisible() && !m_closing && m_hasAnchor && parentWidget()) {
        const QPoint topLeft = popoverPosForAnchor(m_lastAnchor, m_cardRect.size(), parentWidget());
        move(topLeft.x() - kPopMargin, topLeft.y() - kPopMargin);
    }
    update();
}

void TagPickPopover::setSelectedTags(const QStringList& ids) {
    m_selected = ids;
    update();
}

void TagPickPopover::setDark(bool dark) {
    m_dark = dark;
    updateInputStyle();
    update();
}

void TagPickPopover::popup(const QRect& anchorInParent) {
    if (!parentWidget())
        return;
    m_anim->stop();
    m_closing = false;
    setAttribute(Qt::WA_TransparentForMouseEvents, false);
    if (isVisible())
        hide();

    m_lastAnchor = anchorInParent;
    m_hasAnchor = true;
    m_scrollY = 0;
    m_hover = -1;
    updateGeometryAndInput();

    const QPoint topLeft = popoverPosForAnchor(anchorInParent, m_cardRect.size(), parentWidget());
    move(topLeft.x() - kPopMargin, topLeft.y() - kPopMargin);

    setProgress(0.0);
    show();
    raise();

    tokens::motion::run(m_anim, 0.0, true);
}

void TagPickPopover::closePopover() {
    if (!isVisible() || m_closing)
        return;
    m_closing = true;
    m_hover = -1;
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    tokens::motion::run(m_anim, m_progress, false);
}

int TagPickPopover::hitRow(const QPointF& pos) const {
    const QRect listRect(m_cardRect.left() + kTpPad, m_cardRect.top() + kTpPad,
                         m_cardRect.width() - 2 * kTpPad, listHeight());
    if (!listRect.contains(pos.toPoint()) || m_tags.isEmpty())
        return -1;
    const qreal localY = pos.y() - listRect.top() + m_scrollY;
    const int i = int(localY / kTpRow);
    return (i >= 0 && i < m_tags.size()) ? i : -1;
}

void TagPickPopover::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    tokens::motion::applyEntry(p, m_progress, QPointF(m_cardRect.center().x(), m_cardRect.top()));

    const tokens::Palette tk = pal(m_dark);
    paintSheetPanel(p, QRectF(m_cardRect), tokens::radius::Panel, sheetColors(m_dark).menu, m_dark);

    const QRect listRect(m_cardRect.left() + kTpPad, m_cardRect.top() + kTpPad,
                         m_cardRect.width() - 2 * kTpPad, listHeight());
    p.save();
    p.setClipRect(listRect);

    if (m_tags.isEmpty()) {
        p.setFont(appUiFont(13.0, QFont::Medium));
        p.setPen(tk.faint);
        p.drawText(listRect.adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   QStringLiteral("Sin etiquetas"));
    } else {
        for (int i = 0; i < m_tags.size(); ++i) {
            const TagInfo& tag = m_tags.at(i);
            const QRectF row(listRect.left(), listRect.top() + i * kTpRow - m_scrollY,
                             listRect.width(), kTpRow - 2);
            if (row.bottom() < listRect.top() || row.top() > listRect.bottom())
                continue;
            const bool checked = m_selected.contains(tag.id);
            const bool hov = (i == m_hover);
            if (hov) {
                p.setPen(Qt::NoPen);
                p.setBrush(tk.hover);
                p.drawRoundedRect(row, 14, 14);
            }
            const QRectF box(row.left() + 8, row.center().y() - 7.5, 15, 15);
            if (checked) {
                p.setPen(Qt::NoPen);
                p.setBrush(tk.accent);
                p.drawRoundedRect(box, 4, 4);
                paintUiIcon(&p, box.adjusted(2.0, 2.0, -2.0, -2.0), QStringLiteral("check"), tk.accentFg);
            } else {
                p.setPen(QPen(m_dark ? QColor(255, 255, 255, 70) : QColor(0xC4, 0xC4, 0xCB), 1.5));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(box.adjusted(0.75, 0.75, -0.75, -0.75), 4, 4);
            }

            const qreal dotX = box.right() + 9;
            p.setPen(Qt::NoPen);
            p.setBrush(tokens::folderColor(tag.colorIndex).flap);
            p.drawEllipse(QRectF(dotX, row.center().y() - 4.0, 8, 8));

            const qreal textX = dotX + 15;
            const qreal textW = std::max<qreal>(20, row.right() - 8 - textX);
            const QFont f = appUiFont(15, checked ? QFont::DemiBold : QFont::Medium);
            p.setFont(f);
            p.setPen(tk.text);
            p.drawText(QRectF(textX, row.top(), textW, row.height()), Qt::AlignVCenter | Qt::AlignLeft,
                       QFontMetrics(f).elidedText(tag.name, Qt::ElideRight, qRound(textW)));
        }
    }
    p.restore();

    const int sepY = m_cardRect.bottom() - kTpPad - kTpInputH;
    p.fillRect(QRect(m_cardRect.left() + 10, sepY, m_cardRect.width() - 20, 1), tk.border);
    paintUiIcon(&p, QRectF(m_cardRect.left() + kTpPad + 8, sepY + (kTpInputH - 13) / 2.0, 13, 13),
                QStringLiteral("plus"), tk.muted);
}

void TagPickPopover::mouseMoveEvent(QMouseEvent* e) {
    if (m_closing)
        return;
    const int h = hitRow(e->position());
    if (h != m_hover) {
        m_hover = h;
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void TagPickPopover::wheelEvent(QWheelEvent* e) {
    if (maxScroll() <= 0) {
        QWidget::wheelEvent(e);
        return;
    }
    m_scrollY = std::clamp(m_scrollY - qRound(wheelScroll(*e).y()), 0, maxScroll());
    update();
    e->accept();
}

void TagPickPopover::leaveEvent(QEvent*) {
    if (m_hover != -1) {
        m_hover = -1;
        update();
    }
}

void TagPickPopover::mouseReleaseEvent(QMouseEvent* e) {
    if (m_closing || e->button() != Qt::LeftButton)
        return;
    const int h = hitRow(e->position());
    if (h >= 0) {
        const QString& id = m_tags.at(h).id;
        if (m_selected.contains(id))
            m_selected.removeAll(id);
        else
            m_selected.append(id);
        update();
        emit selectionChanged(m_selected);
    }
}

void TagPickPopover::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape) {
        closePopover();
        e->accept();
        return;
    }
    QWidget::keyPressEvent(e);
}

bool TagPickPopover::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_newEdit && event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Escape) {
            closePopover();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace finily
