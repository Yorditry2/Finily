#include "ui/editor/EditorLayersPopover.h"

#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorSheet.h"

#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSignalBlocker>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {

void drawEyeIcon(QPainter& p, const QRectF& box, bool visible, const QColor& color) {
    const QPointF c = box.center();
    const qreal rx = box.width() * 0.42;
    const qreal ry = box.height() * 0.27;
    QPainterPath eye;
    eye.moveTo(c.x() - rx, c.y());
    eye.quadTo(c.x(), c.y() - ry * 2.0, c.x() + rx, c.y());
    eye.quadTo(c.x(), c.y() + ry * 2.0, c.x() - rx, c.y());
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(eye);
    if (visible) {
        p.setBrush(color);
        p.drawEllipse(c, 2.5, 2.5);
    } else {
        p.drawLine(QPointF(c.x() - rx * 0.85, c.y() + ry * 1.15),
                   QPointF(c.x() + rx * 0.85, c.y() - ry * 1.15));
    }
    p.restore();
}

} // namespace

// ---------------- LayerList ----------------

class EditorLayersPopover::LayerList : public EditorScrollView {
public:
    explicit LayerList(QWidget* parent) : EditorScrollView(parent) {
        m_liftTimer.setSingleShot(true);
        m_liftTimer.setInterval(260);
        connect(&m_liftTimer, &QTimer::timeout, this, [this] {
            if (m_pressRow >= 0 && m_pressRow < m_layers.size() && m_layers.size() > 1) {
                m_lifted = true;
                m_dragRow = m_pressRow;
                m_dropRow = m_pressRow;
                update();
            }
        });
    }

    std::function<void(int layerIndex)> onSelect;
    std::function<void(int layerIndex)> onToggleVisible;
    std::function<void(int layerIndex)> onToggleLocked;
    std::function<void(int fromIndex, int toIndex)> onMove;

    void setData(const QVector<PageLayer>& layers, const QString& activeId, const QVector<int>& counts) {
        m_layers = layers;
        m_activeId = activeId;
        m_counts = counts;
        setContentHeight(std::max<qreal>(0.0, m_layers.size() * kRowH));
        update();
    }

protected:
    static constexpr qreal kRowH = 54.0;

    int rowToLayerIndex(int row) const { return int(m_layers.size()) - 1 - row; }
    QRectF eyeRect(int row) const { return QRectF(width() - 68.0, row * kRowH + 11.0, 30.0, 30.0); }
    QRectF lockRect(int row) const { return QRectF(width() - 34.0, row * kRowH + 11.0, 30.0, 30.0); }

    int itemAt(const QPointF& pos) const override {
        const int row = int(std::floor(pos.y() / kRowH));
        if (row < 0 || row >= m_layers.size())
            return -1;
        if (lockRect(row).contains(pos))
            return row * 3 + 2;
        if (eyeRect(row).contains(pos))
            return row * 3 + 1;
        return row * 3;
    }

    void itemTapped(int code) override {
        const int row = code / 3;
        if (row < 0 || row >= m_layers.size())
            return;
        const int idx = rowToLayerIndex(row);
        if (code % 3 == 2) {
            if (onToggleLocked)
                onToggleLocked(idx);
        } else if (code % 3 == 1) {
            if (onToggleVisible)
                onToggleVisible(idx);
        } else if (onSelect) {
            onSelect(idx);
        }
    }

    void wheelEvent(QWheelEvent* event) override {
        if (m_lifted) {
            event->ignore();
            return;
        }
        EditorScrollView::wheelEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override {
        const QPointF contentPos = event->position() + QPointF(0.0, offset());
        const int code = itemAt(contentPos);
        if (event->button() == Qt::LeftButton && code >= 0 && code % 3 == 0 && m_layers.size() > 1) {
            m_pressRow = code / 3;
            m_pressPos = event->position();
            m_liftTimer.start();
        } else {
            m_pressRow = -1;
        }
        EditorScrollView::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (m_lifted) {
            const qreal y = event->position().y() + offset();
            m_dropRow = std::clamp(int(std::floor(y / kRowH)), 0, int(m_layers.size()) - 1);
            update();
            return;
        }
        if (m_liftTimer.isActive() && QLineF(event->position(), m_pressPos).length() > 10.0) {
            m_liftTimer.stop();
            m_pressRow = -1;
        }
        EditorScrollView::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        m_liftTimer.stop();
        if (m_lifted) {
            const int fromRow = m_dragRow;
            const int toRow = m_dropRow;
            m_lifted = false;
            m_dragRow = -1;
            m_dropRow = -1;
            m_pressRow = -1;
            update();
            if (fromRow >= 0 && toRow >= 0 && fromRow != toRow && onMove)
                onMove(rowToLayerIndex(fromRow), rowToLayerIndex(toRow));
            return;
        }
        m_pressRow = -1;
        EditorScrollView::mouseReleaseEvent(event);
    }

    void paintContent(QPainter& p, const QRectF& visible) override {
        for (int row = 0; row < m_layers.size(); ++row) {
            const QRectF r(0.0, row * kRowH + 2.0, width(), kRowH - 6.0);
            if (!r.intersects(visible))
                continue;
            const int idx = rowToLayerIndex(row);
            const PageLayer& layer = m_layers.at(idx);
            const bool active = layer.id == m_activeId || (m_activeId.isEmpty() && idx == 0);
            const bool dragging = m_lifted && row == m_dragRow;

            p.setPen(active ? QPen(m_pal.selectionBlue, 1.4) : QPen(Qt::NoPen));
            p.setBrush(dragging ? m_pal.fill2 : (active ? m_pal.fill2 : m_pal.fill1));
            p.drawRoundedRect(r, 12.0, 12.0);

            if (m_lifted && m_dropRow == row && row != m_dragRow) {
                const qreal lineY = row < m_dragRow ? r.top() - 2.0 : r.bottom() + 2.0;
                p.setPen(QPen(m_pal.selectionBlue, 2.2, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(8.0, lineY), QPointF(width() - 8.0, lineY));
            }

            // Indicador sutil de agarre para reordenar
            if (m_layers.size() > 1) {
                p.setPen(QPen(m_pal.text2, 1.4, Qt::SolidLine, Qt::RoundCap));
                const qreal gx = 12.0;
                const qreal gy = r.center().y();
                p.drawLine(QPointF(gx, gy - 3.5), QPointF(gx + 8.0, gy - 3.5));
                p.drawLine(QPointF(gx, gy + 3.5), QPointF(gx + 8.0, gy + 3.5));
            }

            const qreal textX = m_layers.size() > 1 ? 28.0 : 12.0;
            const qreal textW = std::max(40.0, width() - textX - 74.0);
            p.setFont(editorFont(14.0, active ? QFont::DemiBold : QFont::Medium));
            QColor hiddenCol = m_pal.text2;
            hiddenCol.setAlphaF(0.55f);
            p.setPen(layer.visible ? m_pal.text : hiddenCol);
            p.drawText(QRectF(textX, r.top() + 7.0, textW, 20.0), Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(layer.name, Qt::ElideRight, int(textW)));

            const int cnt = idx < m_counts.size() ? m_counts.at(idx) : 0;
            const int pct = int(std::lround(std::clamp(layer.opacity, 0.05, 1.0) * 100.0));
            const QString meta = cnt == 1
                ? QStringLiteral("1 elemento · %1%").arg(pct)
                : QStringLiteral("%1 elementos · %2%").arg(cnt).arg(pct);
            p.setFont(editorTabularFont(11.5, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(QRectF(textX, r.top() + 26.0, textW, 16.0), Qt::AlignLeft | Qt::AlignVCenter, meta);

            const QRectF er = eyeRect(row);
            drawEyeIcon(p, er.adjusted(5.0, 5.0, -5.0, -5.0), layer.visible,
                        layer.visible ? m_pal.text2 : hiddenCol);

            const QRectF lr = lockRect(row);
            paintUiIcon(&p, lr.adjusted(7.0, 7.0, -7.0, -7.0),
                        layer.locked ? QStringLiteral("lock") : QStringLiteral("unlock"),
                        layer.locked ? m_pal.selectionBlue : hiddenCol, QStringLiteral("editor"));
        }
    }

private:
    QVector<PageLayer> m_layers;
    QVector<int> m_counts;
    QString m_activeId;
    QTimer m_liftTimer;
    QPointF m_pressPos;
    int m_pressRow = -1;
    int m_dragRow = -1;
    int m_dropRow = -1;
    bool m_lifted = false;
};

// ---------------- EditorLayersPopover ----------------

EditorLayersPopover::EditorLayersPopover(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent), m_canvas(canvas) {
    setCornerRadius(18.0);
    setFixedSize(316, 260);

    m_addBtn = new EditorPillButton(tr("+ Nueva"), true, this);
    connect(m_addBtn, &EditorPillButton::clicked, this, [this] {
        if (!m_canvas)
            return;
        finishRename(false);
        m_canvas->addLayer();
        syncFromCanvas();
    });

    m_list = new LayerList(this);
    m_list->onSelect = [this](int idx) {
        if (!m_canvas || idx < 0 || idx >= m_layers.size())
            return;
        finishRename(false);
        m_canvas->setActiveLayer(m_layers.at(idx).id);
        syncFromCanvas();
    };
    m_list->onToggleVisible = [this](int idx) {
        if (!m_canvas || idx < 0 || idx >= m_layers.size())
            return;
        m_canvas->setLayerVisible(m_layers.at(idx).id, !m_layers.at(idx).visible);
        syncFromCanvas();
    };
    m_list->onToggleLocked = [this](int idx) {
        if (!m_canvas || idx < 0 || idx >= m_layers.size())
            return;
        m_canvas->setLayerLocked(m_layers.at(idx).id, !m_layers.at(idx).locked);
        syncFromCanvas();
    };
    m_list->onMove = [this](int fromIdx, int toIdx) {
        if (!m_canvas)
            return;
        m_canvas->moveLayer(fromIdx, toIdx);
        syncFromCanvas();
    };

    m_opacitySlider = new EditorSlider(this);
    m_opacitySlider->setRange(10.0, 100.0, 1.0);
    m_opacitySlider->setFixedHeight(26);
    connect(m_opacitySlider, &EditorSlider::valueChanged, this, [this](double v) {
        if (!m_canvas)
            return;
        m_canvas->setLayerOpacity(m_activeId, v / 100.0);
        syncFromCanvas();
    });

    m_renameEdit = new EditorLineEdit(this);
    m_renameEdit->setPlaceholderText(tr("Nombre de la capa"));
    m_renameEdit->hide();
    connect(m_renameEdit, &QLineEdit::returnPressed, this, [this] { finishRename(true); });

    m_renameBtn = new EditorPillButton(tr("Renombrar"), false, this);
    connect(m_renameBtn, &EditorPillButton::clicked, this, [this] {
        if (m_renaming)
            finishRename(true);
        else
            startRename();
    });

    m_mergeBtn = new EditorPillButton(tr("Combinar"), false, this);
    connect(m_mergeBtn, &EditorPillButton::clicked, this, [this] {
        if (!m_canvas)
            return;
        finishRename(false);
        m_canvas->mergeLayerDown(m_activeId);
        syncFromCanvas();
    });

    m_deleteBtn = new EditorPillButton(tr("Eliminar"), false, this);
    m_deleteBtn->setDanger(true);
    connect(m_deleteBtn, &EditorPillButton::clicked, this, [this] {
        if (!m_canvas || m_layers.size() <= 1)
            return;
        finishRename(false);
        m_canvas->removeLayer(m_activeId);
        syncFromCanvas();
    });

    hide();
}

int EditorLayersPopover::activeLayerIndex() const {
    for (int i = 0; i < m_layers.size(); ++i) {
        if (m_layers.at(i).id == m_activeId)
            return i;
    }
    return 0;
}

void EditorLayersPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_addBtn->applyEditorTheme(dark);
    m_list->applyEditorTheme(dark);
    m_opacitySlider->applyEditorTheme(dark);
    m_renameEdit->applyEditorTheme(dark);
    m_renameBtn->applyEditorTheme(dark);
    m_mergeBtn->applyEditorTheme(dark);
    m_deleteBtn->applyEditorTheme(dark);
}

void EditorLayersPopover::syncFromCanvas() {
    if (!m_canvas)
        return;
    m_layers = m_canvas->currentLayers();
    m_activeId = m_canvas->activeLayerId();
    QVector<int> counts;
    counts.reserve(m_layers.size());
    for (const auto& l : std::as_const(m_layers))
        counts.append(m_canvas->layerItemCount(l.id));
    m_list->setData(m_layers, m_activeId, counts);

    const int idx = activeLayerIndex();
    if (idx >= 0 && idx < m_layers.size()) {
        const QSignalBlocker b(m_opacitySlider);
        m_opacitySlider->setFillColor(m_pal.selectionBlue);
        m_opacitySlider->setValue(std::round(std::clamp(m_layers.at(idx).opacity, 0.10, 1.0) * 100.0));
    }
    layoutControls();
    update();
}

void EditorLayersPopover::startRename() {
    const int idx = activeLayerIndex();
    if (idx < 0 || idx >= m_layers.size())
        return;
    m_renaming = true;
    m_renamingId = m_layers.at(idx).id;
    m_renameEdit->setText(m_layers.at(idx).name);
    m_renameBtn->setText(tr("Guardar"));
    layoutControls();
    m_renameEdit->show();
    m_renameEdit->setFocus();
    m_renameEdit->selectAll();
    update();
}

void EditorLayersPopover::finishRename(bool commit) {
    if (!m_renaming)
        return;
    const QString text = m_renameEdit->text().trimmed();
    const QString targetId = m_renamingId;
    m_renaming = false;
    m_renamingId.clear();
    m_renameEdit->hide();
    m_renameBtn->setText(tr("Renombrar"));
    if (commit && m_canvas && !text.isEmpty())
        m_canvas->renameLayer(targetId, text);
    layoutControls();
    update();
}

void EditorLayersPopover::hideEvent(QHideEvent* event) {
    finishRename(false);
    EditorGlassCard::hideEvent(event);
}

void EditorLayersPopover::layoutControls() {
    const int listH = std::clamp(int(m_layers.size()) * 54, 62, 232);
    const int renameH = m_renaming ? 40 : 0;
    const int totalH = 48 + listH + 46 + renameH + 46 + 10;
    setFixedSize(316, totalH);

    m_addBtn->setGeometry(width() - 96, 10, 82, 30);
    m_list->setGeometry(12, 48, width() - 24, listH);

    int y = 48 + listH + 10;
    m_opacitySlider->setGeometry(84, y + 6, width() - 138, 26);
    y += 42;

    if (m_renaming) {
        m_renameEdit->setGeometry(14, y, width() - 28, 32);
        m_renameEdit->show();
        y += 40;
    } else {
        m_renameEdit->hide();
    }

    const int idx = activeLayerIndex();
    const bool canMerge = m_layers.size() > 1 && idx > 0;
    const bool canDelete = m_layers.size() > 1;
    m_mergeBtn->setVisible(canMerge);
    m_deleteBtn->setVisible(canDelete);
    if (canMerge && canDelete) {
        m_renameBtn->setGeometry(14, y, 94, 34);
        m_mergeBtn->setGeometry(114, y, 96, 34);
        m_deleteBtn->setGeometry(216, y, 86, 34);
    } else if (canDelete) {
        m_renameBtn->setGeometry(14, y, 140, 34);
        m_deleteBtn->setGeometry(162, y, 140, 34);
    } else {
        m_renameBtn->setGeometry(14, y, width() - 28, 34);
    }
}

void EditorLayersPopover::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.setFont(editorFont(15.0, QFont::DemiBold));
    p.setPen(m_pal.text);
    p.drawText(QRectF(16.0, 10.0, 160.0, 30.0), Qt::AlignLeft | Qt::AlignVCenter, tr("Capas"));

    const int idx = activeLayerIndex();
    const int pct = (idx >= 0 && idx < m_layers.size())
        ? int(std::lround(std::clamp(m_layers.at(idx).opacity, 0.05, 1.0) * 100.0))
        : 100;
    const qreal oy = 48.0 + std::clamp(int(m_layers.size()) * 54, 62, 232) + 12.0;
    p.setFont(editorFont(12.5, QFont::Medium));
    p.setPen(m_pal.text2);
    p.drawText(QRectF(16.0, oy, 64.0, 26.0), Qt::AlignLeft | Qt::AlignVCenter, tr("Opacidad"));
    p.setFont(editorTabularFont(12.5, QFont::DemiBold));
    p.setPen(m_pal.text);
    p.drawText(QRectF(width() - 50.0, oy, 36.0, 26.0), Qt::AlignRight | Qt::AlignVCenter,
               QStringLiteral("%1%").arg(pct));
}

} // namespace finily
