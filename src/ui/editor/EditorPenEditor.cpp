#include "ui/editor/EditorPenEditor.h"

#include "ui/editor/EditorColorPopover.h"
#include "ui/editor/EditorPenDrawing.h"

#include <QPainter>
#include <QPainterPath>

namespace finily {

namespace {
constexpr int kPad = 8, kLeft = 292, kSampleH = 84, kTipY = kPad + kSampleH + 10, kRowsY = kTipY + 36 + 18, kRowH = 42;
constexpr int kColorsH = 247, kAddH = 44;
} // namespace

EditorPenEditor::EditorPenEditor(QWidget* parent)
    : EditorGlassCard(parent) {
    m_tip = new EditorSegControl(this);
    m_tip->setGeometry(kPad, kTipY, kLeft, 36);
    connect(m_tip, &EditorSegControl::currentIndexChanged, this, [this](int i) {
        if (m_pen.marker)
            m_pen.straight = i == 1;
        else
            m_pen.tip = kPens[i].tip;
        update();
    });
    const auto slider = [this](int row) {
        auto* s = new EditorSlider(this);
        s->setGeometry(96, kRowsY + row * kRowH, kLeft + kPad - 106, 22);
        s->setRange(0.0, 1.0, 0.001);
        return s;
    };
    m_width = slider(0);
    connect(m_width, &EditorSlider::valueChanged, this, [this](double v) {
        m_pen.widths[size_t(m_pen.slot)] = sliderToWidth(v, m_pen.marker);
        update();
    });
    m_opacity = slider(1);
    m_opacity->setRange(0.15, 0.9, 0.01);
    connect(m_opacity, &EditorSlider::valueChanged, this, [this](double v) {
        m_pen.opacity = v;
        update();
    });
    m_color = new EditorColorPopover(this);
    m_color->setEmbedded();
    m_color->move(kPad + kLeft + 4, 0);
    m_color->show();
    connect(m_color, &EditorColorPopover::colorPicked, this, [this](const QColor& c) {
        m_pen.color = c;
        update();
    });
    connect(m_color, &EditorColorPopover::dropperRequested, this, &EditorPenEditor::dropperRequested);
    m_add = new EditorChipButton({}, this);
    m_add->setChecked(true);
    m_add->setFixedHeight(kAddH);
    connect(m_add, &EditorChipButton::clicked, this, [this] { emit accepted(m_pen); });
    setFixedSize(kPad + kLeft + 4 + m_color->width(), kColorsH + 6 + kAddH + kPad);
    m_add->setGeometry(kPad, kColorsH + 6, width() - 2 * kPad, kAddH);
    hide();
}

void EditorPenEditor::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_tip->applyEditorTheme(dark);
    m_width->applyEditorTheme(dark);
    m_opacity->applyEditorTheme(dark);
    m_color->applyEditorTheme(dark);
    m_add->applyEditorTheme(dark);
    m_width->setFillColor(m_pal.text);
    m_opacity->setFillColor(m_pal.text);
}

void EditorPenEditor::configure(const InkPreset& start, bool darkSheet, const QColor& sheet) {
    m_pen = start;
    m_darkSheet = darkSheet;
    m_sheet = sheet;
    if (m_pen.marker) {
        m_tip->setOptions({tr("A mano"), tr("Recto")});
        m_tip->setCurrentIndex(m_pen.straight);
    } else {
        QStringList names;
        int now = 0;
        for (int i = 0; i < int(std::size(kPens)); ++i) {
            names << QString::fromUtf8(kPens[i].name);
            now = kPens[i].tip == m_pen.tip ? i : now;
        }
        m_tip->setOptions(names);
        m_tip->setCurrentIndex(now);
    }
    m_width->setValue(widthToSlider(m_pen.widths[size_t(m_pen.slot)], m_pen.marker));
    m_opacity->setValue(m_pen.opacity);
    m_opacity->setVisible(m_pen.marker);
    m_color->setColor(m_pen.color);
    m_add->setText(m_pen.marker ? tr("Agregar resaltador") : tr("Agregar lápiz"));
    update();
}

void EditorPenEditor::setColor(const QColor& color) {
    m_pen.color = color;
    m_color->setColor(color);
    update();
}

void EditorPenEditor::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF sample(kPad + 0.5, kPad + 0.5, kLeft - 1.0, kSampleH - 1.0);
    QPainterPath sheet;
    sheet.addRoundedRect(sample, 14.0, 14.0);
    p.setPen(QPen(m_pal.border, 1.0));
    p.setBrush(m_sheet);
    p.drawPath(sheet);
    p.save();
    p.setClipPath(sheet);
    const double width = m_pen.widths[size_t(m_pen.slot)];
    if (m_pen.marker) {
        QColor ink = m_pen.color;
        ink.setAlphaF(float(m_pen.opacity));
        const QPointF c = sample.center();
        QPainterPath line(c + QPointF(-110.0, m_pen.straight ? 0.0 : 6.0));
        if (m_pen.straight)
            line.lineTo(c + QPointF(110.0, 0.0));
        else
            line.cubicTo(c + QPointF(-40.0, -22.0), c + QPointF(40.0, 24.0), c + QPointF(110.0, -6.0));
        p.setPen(QPen(ink, std::min(width, 60.0), Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawPath(line);
    } else {
        paintPenBrushSample(p, sample.adjusted(16.0, 10.0, -16.0, -10.0), m_pen.tip, width,
                            resolveAdaptableInkColor(m_pen.color, m_darkSheet), 0.5);
    }
    p.restore();
    p.setFont(editorFont(14.0, QFont::Medium));
    p.setPen(m_pal.text);
    p.drawText(QRectF(16.0, kRowsY - 4.0, 80.0, 30.0), Qt::AlignLeft | Qt::AlignVCenter, tr("Grosor"));
    if (m_pen.marker)
        p.drawText(QRectF(16.0, kRowsY + kRowH - 4.0, 80.0, 30.0), Qt::AlignLeft | Qt::AlignVCenter, tr("Opacidad"));
}

} // namespace finily
