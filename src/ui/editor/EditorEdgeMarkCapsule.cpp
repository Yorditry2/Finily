#include "ui/editor/EditorEdgeMarkCapsule.h"

#include "core/FontCatalog.h"
#include "core/ShapeProtocols.h"
#include "ui/Motion.h"
#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"

#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace finily {

// ---------------- EditorEdgeMarkCapsule ----------------

EditorEdgeMarkCapsule::EditorEdgeMarkCapsule(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas) {
    setCornerRadius(23.0);
    hide();

    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(4, 4, 4, 4);
    row->setSpacing(0);

    struct MarkDef { const char* icon; EdgeMarkKind kind; const char* tip; };
    const MarkDef defs[8] = {
        {"mark-tick1", EdgeMarkKind::Tick1, "Rayita"},
        {"mark-tick2", EdgeMarkKind::Tick2, "Dos rayitas"},
        {"mark-parallel", EdgeMarkKind::Parallel1, "Paralelas"},
        {"mark-circle", EdgeMarkKind::Bar, "Bolita / Tope"},
        {"mark-dot", EdgeMarkKind::Divider, "Punto divisor"},
        {"mark-saw", EdgeMarkKind::Zigzag, "Serrucho"},
        {"mark-spring", EdgeMarkKind::Spring, "Resorte"},
        {"mark-wall", EdgeMarkKind::Wall, "Pared rugosa"},
    };

    for (const auto& d : defs) {
        auto* btn = new EditorIconButton(QString::fromLatin1(d.icon), QStringLiteral("editor"), this);
        btn->setFixedSize(38, 38);
        btn->setIconSizePx(20.0);
        btn->setToolTip(QString::fromUtf8(d.tip));
        const QString spec = edgeMarkLabel(d.kind);
        connect(btn, &EditorIconButton::clicked, this, [this, spec] {
            if (m_canvas)
                m_canvas->stampCongruenceMarkAt(m_worldPos, spec);
            hide();
            emit visibilityChanged();
        });
        m_markBtns.append(btn);
        row->addWidget(btn);
    }

    row->addSpacing(6);

    m_highlightBtn = new EditorChipButton(QStringLiteral("Resaltar tramo"), this);
    m_highlightBtn->setDotColor(m_activeColor);
    connect(m_highlightBtn, &EditorChipButton::clicked, this, [this] {
        if (m_canvas)
            m_canvas->highlightSegmentAt(m_worldPos, m_activeColor, 0);
        hide();
        emit visibilityChanged();
    });
    row->addWidget(m_highlightBtn);
    adjustSize();
}

void EditorEdgeMarkCapsule::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    for (auto* b : m_markBtns)
        b->applyEditorTheme(dark);
    if (m_highlightBtn)
        m_highlightBtn->applyEditorTheme(dark);
}

void EditorEdgeMarkCapsule::showAtWorldPoint(const QPointF& worldPos, const QColor& activeColor) {
    m_worldPos = worldPos;
    if (activeColor.isValid())
        m_activeColor = activeColor;
    if (m_highlightBtn)
        m_highlightBtn->setDotColor(m_activeColor);
    adjustSize();
    show();
    raise();
    playEntry(this);
}

} // namespace finily
