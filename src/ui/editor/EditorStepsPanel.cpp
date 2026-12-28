#include "ui/editor/EditorStepsPanel.h"

#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorSheet.h"

#include <QHash>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace finily {

namespace {
constexpr int kHeader = 48, kHint = 40;
} // namespace

class EditorStepsPanel::StepList : public EditorScrollView {
public:
    StepList(CanvasWidget* canvas, QWidget* parent) : EditorScrollView(parent), m_canvas(canvas) { setMouseTracking(true); }

    void sync() {
        const auto before = m_steps.size();
        m_steps = m_canvas->steps();
        const quint64 revision = m_canvas->contentRevision();
        if (revision != m_revision || m_page != m_canvas->currentPageIndex()) {
            m_thumbs.clear();
            m_revision = revision;
            m_page = m_canvas->currentPageIndex();
        }
        setContentHeight(m_steps.size() * kRow);
        if (m_steps.size() == before + 1) // lo recién añadido, a la vista
            scrollTo(contentHeight(), true);
        update();
    }
    bool isEmpty() const { return m_steps.isEmpty(); }

protected:
    enum Part { Body, Join, Remove, Repeat, kParts };
    static constexpr qreal kRow = 66.0;

    QRectF rowRect(int row) const { return {0.0, row * kRow + 3.0, double(width()), kRow - 6.0}; }
    QRectF thumbRect(int row) const { return rowRect(row).adjusted(34.0, 5.0, -68.0, -5.0); }
    QRectF partRect(int row, Part part) const {
        const QRectF r = rowRect(row);
        return {r.right() - (part == Join ? 64.0 : 34.0), r.center().y() - 15.0, 30.0, 30.0};
    }

    int itemAt(const QPointF& pos) const override {
        const int row = int(std::floor(pos.y() / kRow));
        if (row < 0 || row >= m_steps.size())
            return -1;
        if (m_canvas->canRepeatStep(m_steps.at(row).step)) // lo ya visto en clase se repite, no se reordena
            return row * kParts + (partRect(row, Repeat).contains(pos) ? Repeat : Body);
        for (const Part part : {Join, Remove})
            if (partRect(row, part).contains(pos) && !(part == Join && row == 0))
                return row * kParts + part;
        return row * kParts;
    }

    void itemTapped(int code) override {
        const int row = code / kParts;
        if (row >= m_steps.size())
            return;
        const int step = m_steps.at(row).step;
        switch (code % kParts) {
        case Join: m_canvas->joinStep(row); break;
        case Remove: m_canvas->removeStep(step); break;
        case Repeat: m_canvas->repeatStep(step); break;
        default:
            if (m_canvas->isStepPending(step))
                m_canvas->showStep(step);
            else
                m_canvas->focusStep(step);
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        const int code = itemAt(event->position() + QPointF(0.0, offset()));
        m_pressRow = event->button() == Qt::LeftButton && code >= 0 && code % kParts == Body ? code / kParts : -1;
        m_pressY = event->position().y();
        EditorScrollView::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        const qreal y = event->position().y();
        if (m_pressRow >= 0 && m_steps.size() > 1 && std::abs(y - m_pressY) > 6.0) {
            m_drop = std::clamp(int(std::lround((y + offset()) / kRow)), 0, int(m_steps.size()));
            if (y < 24.0 || y > height() - 24.0)
                scrollTo(offset() + (y < 24.0 ? -14.0 : 14.0), false);
            update();
            return;
        }
        if (m_drop < 0)
            EditorScrollView::mouseMoveEvent(event);
        const int code = itemAt(event->position() + QPointF(0.0, offset()));
        setToolTip(code < 0 || code % kParts == Body ? QString()
                   : code % kParts == Repeat ? EditorStepsPanel::tr("Repetir")
                   : code % kParts == Join ? EditorStepsPanel::tr("Que salga junto al anterior")
                                           : EditorStepsPanel::tr("Mostrar siempre"));
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        const int from = std::exchange(m_pressRow, -1), gap = std::exchange(m_drop, -1);
        if (gap < 0) {
            EditorScrollView::mouseReleaseEvent(event);
            return;
        }
        cancelScrollDrag();
        const int to = gap > from ? gap - 1 : gap;
        if (to != from)
            m_canvas->moveStep(from, to);
        update();
    }

    void paintContent(QPainter& p, const QRectF& visible) override {
        const bool live = m_canvas->isAudienceWatching();
        for (int row = 0; row < m_steps.size(); ++row) {
            const QRectF r = rowRect(row);
            if (!r.intersects(visible))
                continue;
            const auto& info = m_steps.at(row);
            const bool shown = live && !m_canvas->isStepPending(info.step);
            const bool focused = info.step == m_canvas->focusedStep();
            p.save();
            if ((m_drop >= 0 && row == m_pressRow) || shown)
                p.setOpacity(0.45);
            p.setPen(focused ? QPen(m_pal.selectionBlue, 1.5) : QPen(Qt::NoPen));
            p.setBrush(m_pal.fill1);
            p.drawRoundedRect(r.adjusted(1.0, 0.0, -1.0, 0.0), 12.0, 12.0);
            const QRectF number(r.left(), r.top(), 34.0, r.height());
            if (shown) {
                paintUiIcon(&p, QRectF(number.center() - QPointF(8.0, 8.0), QSizeF(16.0, 16.0)),
                            QStringLiteral("check"), m_pal.text2);
            } else {
                p.setFont(editorTabularFont(14.0, QFont::DemiBold));
                p.setPen(m_pal.text);
                p.drawText(number, Qt::AlignCenter, QString::number(row + 1));
            }
            const QRectF at = thumbRect(row);
            p.drawPixmap(at.topLeft(), thumb(info, at.size()));
            const bool repeat = m_canvas->canRepeatStep(info.step);
            if (row > 0 && !repeat)
                paintUiIcon(&p, partRect(row, Join).adjusted(6.0, 6.0, -6.0, -6.0), QStringLiteral("group"),
                            m_pal.text2, QStringLiteral("editor"));
            if (!repeat)
                paintUiIcon(&p, partRect(row, Remove).adjusted(7.0, 7.0, -7.0, -7.0), QStringLiteral("x"), m_pal.text2);
            p.restore();
            if (repeat)
                paintUiIcon(&p, partRect(row, Repeat).adjusted(6.0, 6.0, -6.0, -6.0), QStringLiteral("refresh"), m_pal.text);
        }
        if (m_drop >= 0) {
            const qreal y = std::clamp(m_drop * kRow, 2.0, m_steps.size() * kRow - 2.0);
            p.setPen(QPen(m_pal.selectionBlue, 2.2, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(8.0, y), QPointF(width() - 8.0, y));
        }
    }

private:
    const QPixmap& thumb(const CanvasWidget::StepInfo& info, const QSizeF& size) {
        QPixmap& pix = m_thumbs[info.step];
        const double dpr = devicePixelRatioF();
        const QSize pixels = (size * dpr).toSize();
        if (pix.size() == pixels)
            return pix;
        pix = QPixmap(pixels);
        pix.setDevicePixelRatio(dpr);
        pix.fill(Qt::transparent);
        QPainter p(&pix);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        p.setPen(Qt::NoPen);
        p.setBrush(m_canvas->paperColor());
        p.drawRoundedRect(QRectF(QPointF(), size), 7.0, 7.0);
        // Lo pequeño no se agranda: una letra sigue pareciendo una letra.
        QRectF world = info.bounds.adjusted(-6.0, -6.0, 6.0, 6.0);
        const QSizeF room = size - QSizeF(8.0, 6.0);
        const double scale = std::min({1.0, room.width() / world.width(), room.height() / world.height()});
        QRectF target(QPointF(), world.size() * scale);
        target.moveCenter(QRectF(QPointF(), size).center());
        m_canvas->renderStep(p, world, target, info.step, std::numeric_limits<int>::max());
        return pix;
    }

    CanvasWidget* m_canvas;
    QVector<CanvasWidget::StepInfo> m_steps;
    QHash<int, QPixmap> m_thumbs;
    quint64 m_revision = 0;
    int m_page = -1;
    int m_pressRow = -1;
    int m_drop = -1; // hueco donde caería: 0 antes del primero
    qreal m_pressY = 0.0;
};

EditorStepsPanel::EditorStepsPanel(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent), m_canvas(canvas), m_list(new StepList(canvas, this)),
      m_close(new EditorIconButton(QStringLiteral("x"), QStringLiteral("ui"), this)),
      m_order(new EditorPillButton(tr("Ordenar como lo hice"), true, this)) {
    setObjectName(QStringLiteral("stepsPanel"));
    setCornerRadius(18.0);
    connect(m_close, &EditorIconButton::clicked, this, &EditorStepsPanel::closeRequested);
    connect(m_order, &EditorPillButton::clicked, canvas, &CanvasWidget::orderStepsAsMade);
    connect(canvas, &CanvasWidget::stepsChanged, this, &EditorStepsPanel::syncFromCanvas);
    connect(canvas, &CanvasWidget::stepFocused, this, &EditorStepsPanel::syncFromCanvas);
    connect(canvas, &CanvasWidget::stepShown, this, &EditorStepsPanel::syncFromCanvas);
    hide();
}

void EditorStepsPanel::syncFromCanvas() {
    if (!isVisible() || !m_canvas)
        return;
    m_list->sync();
    m_order->setVisible(m_canvas->canOrderSteps());
    update();
}

void EditorStepsPanel::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_list->applyEditorTheme(dark);
    m_close->applyEditorTheme(dark);
    m_order->applyEditorTheme(dark);
}

void EditorStepsPanel::showEvent(QShowEvent* event) {
    EditorGlassCard::showEvent(event);
    m_canvas->setPreparingSteps(true);
    syncFromCanvas();
}

void EditorStepsPanel::hideEvent(QHideEvent* event) {
    EditorGlassCard::hideEvent(event);
    if (m_canvas)
        m_canvas->setPreparingSteps(false);
}

void EditorStepsPanel::resizeEvent(QResizeEvent* event) {
    EditorGlassCard::resizeEvent(event);
    m_close->move(width() - m_close->width() - 10, (kHeader - m_close->height()) / 2 + 2);
    m_order->resize(m_order->sizeHint());
    m_order->move((width() - m_order->width()) / 2, 250);
    m_list->setGeometry(10, kHeader, width() - 20, std::max(0, height() - kHeader - kHint));
}

void EditorStepsPanel::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    const EditorPalette& pal = palette();
    p.setFont(editorFont(15.0, QFont::DemiBold));
    p.setPen(pal.text);
    p.drawText(QRect(18, 2, width() - 70, kHeader), Qt::AlignLeft | Qt::AlignVCenter, tr("Orden de la clase"));
    p.setFont(editorFont(12.5));
    p.setPen(pal.text2);
    const bool picking = m_canvas && m_canvas->isPickingSteps();
    const bool arrow = m_canvas && (m_canvas->tool() == ToolType::Select || m_canvas->tool() == ToolType::Lasso);
    if (m_list->isEmpty()) {
        p.drawText(rect().adjusted(28, 90, -28, -90), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
                   tr("Toca en la hoja lo primero que quieres que aparezca. Luego lo segundo, y así.\n\n"
                      "Para que varias cosas salgan juntas, enciérralas."));
        return;
    }
    p.drawText(QRect(10, height() - kHint, width() - 20, kHint - 4), Qt::AlignCenter,
               !picking ? tr("Toca para mostrar o resaltar")
               : arrow ? tr("Toca o encierra para añadir") : tr("Con la flecha, toca para añadir"));
}

} // namespace finily
