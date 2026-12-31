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
#include <utility>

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
    std::function<void(int layerIndex, const QRectF& button)> onMore; // el botón, en coordenadas de la lista
    std::function<void(int fromIndex, int toIndex)> onMove;

    static constexpr QSize kThumb{58, 42};
    static constexpr qreal kRowH = 60.0;

    QRectF nameRect(int layerIndex) const {
        const QRectF r = rowRect(int(m_layers.size()) - 1 - layerIndex);
        return QRectF(kTextX - 8.0, r.top() + 6.0 - offset(), width() - kTextX + 2.0, 32.0);
    }

    void setThumbs(const QVector<QPixmap>& thumbs) { m_thumbs = thumbs; }

    void setData(const QVector<PageLayer>& layers, const QString& activeId, const QVector<int>& counts) {
        m_layers = layers;
        m_activeId = activeId;
        m_counts = counts;
        setContentHeight(std::max<qreal>(0.0, m_layers.size() * kRowH));
        update();
    }

protected:
    static constexpr qreal kTextX = 76.0;
    static constexpr int kParts = 4; // la fila, el ojo, el candado y ⋯

    int rowToLayerIndex(int row) const { return int(m_layers.size()) - 1 - row; }
    QRectF rowRect(int row) const { return QRectF(0.0, row * kRowH + 2.0, width(), kRowH - 4.0); }
    QRectF buttonRect(int row, int part) const { return QRectF(width() - 4.0 - (kParts - part) * 34.0, row * kRowH + 13.0, 34.0, 34.0); }

    int itemAt(const QPointF& pos) const override {
        const int row = int(std::floor(pos.y() / kRowH));
        if (row < 0 || row >= m_layers.size())
            return -1;
        for (int part = 1; part < kParts; ++part)
            if (buttonRect(row, part).contains(pos))
                return row * kParts + part;
        return row * kParts;
    }

    void itemTapped(int code) override {
        const int row = code / kParts;
        if (row < 0 || row >= m_layers.size())
            return;
        const int idx = rowToLayerIndex(row);
        if (code % kParts == 3) {
            if (onMore)
                onMore(idx, buttonRect(row, 3).translated(0.0, -offset()));
        } else if (code % kParts == 2) {
            if (onToggleLocked)
                onToggleLocked(idx);
        } else if (code % kParts == 1) {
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
        if (event->button() == Qt::LeftButton && code >= 0 && code % kParts == 0 && m_layers.size() > 1) {
            m_pressRow = code / kParts;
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
            const QRectF r = rowRect(row);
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

            const QRectF thumb(QPointF(8.0, r.center().y() - kThumb.height() / 2.0), QSizeF(kThumb));
            QPainterPath frame;
            frame.addRoundedRect(thumb, 7.0, 7.0);
            p.save();
            p.setClipPath(frame, Qt::IntersectClip);
            p.setOpacity(layer.visible ? 1.0 : 0.35);
            if (idx < m_thumbs.size())
                p.drawPixmap(thumb, m_thumbs.at(idx), QRectF(m_thumbs.at(idx).rect()));
            p.restore();
            p.setPen(m_pal.sep);
            p.setBrush(Qt::NoBrush);
            p.drawPath(frame);

            const qreal textW = std::max(40.0, buttonRect(row, 1).left() - kTextX - 4.0);
            p.setFont(editorFont(14.0, active ? QFont::DemiBold : QFont::Medium));
            QColor hiddenCol = m_pal.text2;
            hiddenCol.setAlphaF(0.55f);
            p.setPen(layer.visible ? m_pal.text : hiddenCol);
            p.drawText(QRectF(kTextX, r.top() + 9.0, textW, 20.0), Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(layer.name, Qt::ElideRight, int(textW)));

            const int cnt = idx < m_counts.size() ? m_counts.at(idx) : 0;
            const int pct = int(std::lround(std::clamp(layer.opacity, 0.05, 1.0) * 100.0));
            QString meta = cnt == 0 ? tr("Vacía") : cnt == 1 ? tr("1 elemento") : tr("%1 elementos").arg(cnt);
            if (pct < 100)
                meta += QStringLiteral(" · %1%").arg(pct);
            p.setFont(editorTabularFont(11.5, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(QRectF(kTextX, r.top() + 29.0, textW, 16.0), Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(meta, Qt::ElideRight, int(textW)));

            drawEyeIcon(p, buttonRect(row, 1).adjusted(7.0, 7.0, -7.0, -7.0), layer.visible,
                        layer.visible ? m_pal.text2 : hiddenCol);
            paintUiIcon(&p, buttonRect(row, 2).adjusted(9.0, 9.0, -9.0, -9.0),
                        layer.locked ? QStringLiteral("lock") : QStringLiteral("unlock"),
                        layer.locked ? m_pal.selectionBlue : hiddenCol, QStringLiteral("editor"));
            paintUiIcon(&p, buttonRect(row, 3).adjusted(8.0, 8.0, -8.0, -8.0), QStringLiteral("more"), m_pal.text2,
                        QStringLiteral("ui"));
        }
    }

private:
    QVector<PageLayer> m_layers;
    QVector<int> m_counts;
    QVector<QPixmap> m_thumbs;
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
    setFixedSize(kWidth, 260);

    m_addBtn = new EditorPillButton(tr("+ Nueva"), true, this);
    connect(m_addBtn, &EditorPillButton::clicked, this, [this] {
        if (!m_canvas)
            return;
        finishRename(true);
        m_canvas->addLayer();
        syncFromCanvas();
    });

    m_list = new LayerList(this);
    m_list->onSelect = [this](int idx) {
        if (!m_canvas || idx < 0 || idx >= m_layers.size())
            return;
        finishRename(true);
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

    m_list->onMore = [this](int idx, const QRectF& button) { openLayerMenu(idx, button); };

    m_opacitySlider = new EditorSlider(this);
    m_opacitySlider->setRange(10.0, 100.0, 1.0);
    m_opacitySlider->setFixedHeight(26);
    connect(m_opacitySlider, &EditorSlider::valueChanged, this, [this](double v) {
        if (!m_canvas)
            return;
        const bool live = m_opacitySlider->isDragging();
        m_canvas->setLayerOpacity(m_activeId, v / 100.0, live);
        if (live) {
            const int idx = activeLayerIndex();
            if (idx >= 0 && idx < m_layers.size())
                m_layers[idx].opacity = std::clamp(v / 100.0, 0.05, 1.0);
            update();
        } else {
            syncFromCanvas();
        }
    });
    connect(m_opacitySlider, &EditorSlider::released, this, [this](double v) {
        if (!m_canvas)
            return;
        m_canvas->setLayerOpacity(m_activeId, v / 100.0, false);
        syncFromCanvas();
    });

    m_renameEdit = new EditorLineEdit(this);
    m_renameEdit->setPlaceholderText(tr("Nombre de la capa"));
    m_renameEdit->hide();
    connect(m_renameEdit, &QLineEdit::returnPressed, this, [this] { finishRename(true); });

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
    m_thumbKey.clear(); // el papel cambia con el tema
    if (isVisible())
        syncFromCanvas();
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
    QStringList key{QString::number(m_canvas->contentRevision()), QString::number(m_canvas->currentPageIndex())};
    for (const auto& l : std::as_const(m_layers))
        key.append(l.id);
    if (key != m_thumbKey) {
        m_thumbKey = key;
        QVector<QPixmap> thumbs;
        for (const auto& l : std::as_const(m_layers))
            thumbs.append(m_canvas->layerThumb(l.id, LayerList::kThumb, devicePixelRatioF()));
        m_list->setThumbs(thumbs);
    }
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

void EditorLayersPopover::openLayerMenu(int idx, const QRectF& button) {
    if (!openMenu || idx < 0 || idx >= m_layers.size())
        return;
    finishRename(true);
    const QString id = m_layers.at(idx).id;
    enum { Rename = 1, Merge, Remove };
    QVector<EditorDropdownItem> items;
    items.append({Rename, tr("Cambiar nombre"), {}, QStringLiteral("pen"), QStringLiteral("ui")});
    if (idx > 0)
        items.append({Merge, tr("Unir con «%1»").arg(m_layers.at(idx - 1).name), {}, QStringLiteral("layers"), QStringLiteral("ui")});
    if (m_layers.size() > 1)
        items.append({Remove, tr("Eliminar capa"), {}, QStringLiteral("trash"), QStringLiteral("ui"), true, true});
    const QRect anchor(m_list->mapTo(parentWidget(), button.topLeft().toPoint()), button.size().toSize());
    openMenu(anchor, items, [this, id](int action) {
        if (!m_canvas)
            return;
        if (action == Rename)
            startRename(id);
        else if (action == Merge)
            m_canvas->mergeLayerDown(id);
        else if (action == Remove)
            m_canvas->removeLayer(id);
        syncFromCanvas();
    });
}

void EditorLayersPopover::startRename(const QString& id) {
    for (int i = 0; i < m_layers.size(); ++i) {
        if (m_layers.at(i).id != id)
            continue;
        m_renamingId = id;
        m_renameEdit->setText(m_layers.at(i).name);
        layoutControls();
        m_renameEdit->show();
        m_renameEdit->raise();
        m_renameEdit->setFocus();
        m_renameEdit->selectAll();
    }
}

void EditorLayersPopover::finishRename(bool commit) {
    if (m_renamingId.isEmpty())
        return;
    const QString id = std::exchange(m_renamingId, {});
    const QString text = m_renameEdit->text().trimmed();
    m_renameEdit->hide();
    if (commit && m_canvas && !text.isEmpty())
        m_canvas->renameLayer(id, text);
    syncFromCanvas();
}

void EditorLayersPopover::hideEvent(QHideEvent* event) {
    finishRename(false);
    m_thumbKey.clear();
    if (m_list)
        m_list->setThumbs({});
    EditorGlassCard::hideEvent(event);
}

void EditorLayersPopover::layoutControls() {
    const int listH = listHeight();
    setFixedSize(kWidth, 48 + listH + 78);
    m_addBtn->setGeometry(width() - 96, 10, 82, 30);
    m_list->setGeometry(12, 48, width() - 24, listH);
    m_opacitySlider->setGeometry(84, 48 + listH + 12, width() - 138, 26);
    for (int i = 0; i < m_layers.size(); ++i)
        if (m_layers.at(i).id == m_renamingId)
            m_renameEdit->setGeometry(m_list->nameRect(i).toRect().translated(m_list->pos()));
}

int EditorLayersPopover::listHeight() const {
    return int(LayerList::kRowH * std::clamp(double(m_layers.size()), 1.0, 4.5));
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
    const qreal oy = 48.0 + listHeight() + 12.0;
    p.setFont(editorFont(12.5, QFont::Medium));
    p.setPen(m_pal.text2);
    p.drawText(QRectF(16.0, oy, 64.0, 26.0), Qt::AlignLeft | Qt::AlignVCenter, tr("Opacidad"));
    p.setFont(editorTabularFont(12.5, QFont::DemiBold));
    p.setPen(m_pal.text);
    p.drawText(QRectF(width() - 50.0, oy, 36.0, 26.0), Qt::AlignRight | Qt::AlignVCenter,
               QStringLiteral("%1%").arg(pct));
    p.setFont(editorFont(12.0, QFont::Medium));
    p.setPen(m_pal.text2);
    p.drawText(QRectF(16.0, oy + 32.0, width() - 32.0, 20.0), Qt::AlignLeft | Qt::AlignVCenter,
               m_layers.size() > 1 ? tr("Solo se toca la elegida. Mantén una para moverla.") : tr("Lo de una capa no estorba a lo de otra."));
}

} // namespace finily
