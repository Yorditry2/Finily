#include "ui/editor/EditorSheet.h"

#include "core/Utils.h"
#include "ui/Motion.h"
#include "ui/UiIcons.h"
#include "ui/home/HomeTheme.h"

#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSignalBlocker>
#include <QTabletEvent>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>
#include <utility>

namespace finily {

// ---------------- EditorPillButton ----------------

EditorPillButton::EditorPillButton(const QString& text, bool accent, QWidget* parent)
    : QWidget(parent),
      m_text(text),
      m_accent(accent) {
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    m_pal = editorPaletteFor(false);
    resize(sizeHint());
}

void EditorPillButton::setText(const QString& text) {
    m_text = text;
    resize(sizeHint());
    update();
}

void EditorPillButton::setActive(bool active) {
    m_active = active;
    setCursor(active ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void EditorPillButton::applyEditorTheme(bool dark) {
    m_pal = editorPaletteFor(dark);
    update();
}

QSize EditorPillButton::sizeHint() const {
    return {int(std::ceil(QFontMetricsF(editorFont(16.0, QFont::DemiBold)).horizontalAdvance(m_text))) + 36, 40};
}

void EditorPillButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (!m_active)
        p.setOpacity(0.4);
    if (m_pressed) {
        p.translate(rect().center());
        p.scale(0.96, 0.96);
        p.translate(-rect().center());
    }
    p.setPen(Qt::NoPen);
    p.setBrush(m_accent ? m_pal.accent
                        : m_hovered ? m_pal.fill2 : m_pal.subtle);
    p.drawRoundedRect(QRectF(rect()), height() * 0.5, height() * 0.5);
    p.setFont(editorFont(16.0, QFont::DemiBold));
    p.setPen(m_accent ? m_pal.accentFg : m_danger ? m_pal.danger : m_pal.text);
    p.drawText(rect(), Qt::AlignCenter, m_text);
}

void EditorPillButton::enterEvent(QEnterEvent*) {
    m_hovered = true;
    update();
}

void EditorPillButton::leaveEvent(QEvent*) {
    m_hovered = false;
    update();
}

void EditorPillButton::mousePressEvent(QMouseEvent* e) {
    m_pressed = m_active && e->button() == Qt::LeftButton;
    update();
}

void EditorPillButton::mouseReleaseEvent(QMouseEvent* e) {
    const bool hit = m_pressed && rect().contains(e->position().toPoint());
    m_pressed = false;
    update();
    if (hit)
        emit clicked();
}

void EditorPillButton::tabletEvent(QTabletEvent* e) {
    e->ignore();
}

// ---------------- EditorForm ----------------

namespace {
constexpr qreal kTileGap = 8.0;
qreal tileHeight(const EditorFormRow& row) { return row.height > 0.0 ? row.height : 92.0; }
const QString kPhotoPick = QStringLiteral("Elegir"), kPhotoRemove = QStringLiteral("Quitar");
constexpr int kTileBase = 1000; // las casillas se cuentan aparte de las filas: fila + 1000 × (casilla + 1)

void styleField(EditorLineEdit* edit, const EditorPalette& pal) {
    edit->setFont(editorFont(15.0, QFont::Medium));
    edit->setStyleSheet(QStringLiteral("QLineEdit { background: %1; color: %2; border: none; border-radius: 10px; padding: 0 12px;"
                                       " selection-background-color: rgba(10,132,255,0.24); selection-color: %2; }"
                                       "QLineEdit:hover, QLineEdit:focus { background: %3; }")
                            .arg(pal.fill1.name(QColor::HexArgb), pal.text.name(), pal.fill2.name(QColor::HexArgb)));
}
} // namespace

EditorForm::EditorForm(QWidget* parent)
    : EditorScrollView(parent) {
    connect(this, &EditorScrollView::scrolled, this, &EditorForm::placeControls);
}

bool EditorForm::inCard(EditorFormRow::Kind kind) {
    return kind != EditorFormRow::Title && kind != EditorFormRow::Note && kind != EditorFormRow::Gap
        && kind != EditorFormRow::Tiles;
}

void EditorForm::applyEditorTheme(bool dark) {
    EditorScrollView::applyEditorTheme(dark);
    for (EditorSegControl* s : std::as_const(m_segs))
        s->applyEditorTheme(dark);
    for (EditorLineEdit* edit : std::as_const(m_fields))
        styleField(edit, m_pal);
    for (EditorSlider* s : std::as_const(m_sliders))
        s->applyEditorTheme(dark);
}

void EditorForm::setRows(const QVector<EditorFormRow>& rows, bool keepScroll) {
    m_rows = rows;
    QHash<QString, EditorSegControl*> oldSegs;
    oldSegs.swap(m_segs);
    QHash<QString, EditorLineEdit*> oldFields;
    oldFields.swap(m_fields);
    QHash<QString, EditorSlider*> oldSliders;
    oldSliders.swap(m_sliders);
    for (const EditorFormRow& row : std::as_const(m_rows)) {
        const QString id = row.id;
        if (row.kind == EditorFormRow::Segments) {
            EditorSegControl* s = oldSegs.take(id);
            if (!s) {
                s = new EditorSegControl(this);
                s->setFixedHeight(row.text.isEmpty() ? 40 : 36);
                connect(s, &EditorSegControl::currentIndexChanged, this,
                        [this, id](int i) { emit segmentPicked(id, i); });
            }
            s->setLabels(row.options);
            s->applyEditorTheme(m_dark);
            s->setCurrentIndex(row.index);
            m_segs.insert(id, s);
        } else if (row.kind == EditorFormRow::Slider) {
            EditorSlider* s = oldSliders.take(id);
            if (!s) {
                s = new EditorSlider(this);
                connect(s, &EditorSlider::valueChanged, this, [this, id](double v) { emit slid(id, v); });
            }
            s->applyEditorTheme(m_dark);
            if (!s->isDragging()) {
                const QSignalBlocker quiet(s);
                s->setRange(row.min, row.max, row.step);
                s->setValue(row.index);
            }
            m_sliders.insert(id, s);
        } else if (row.kind == EditorFormRow::Field) {
            EditorLineEdit* edit = oldFields.take(id);
            if (!edit) {
                edit = new EditorLineEdit(this);
                edit->setFixedHeight(36);
                styleField(edit, m_pal);
                connect(edit, &QLineEdit::textEdited, this, [this, id](const QString& text) { emit edited(id, text); });
                connect(edit, &QLineEdit::editingFinished, this, [this, id] { emit editDone(id); });
            }
            edit->setPlaceholderText(row.hint);
            if (!edit->hasFocus() && edit->text() != row.value) {
                edit->setText(row.value);
                edit->setCursorPosition(0);
            }
            m_fields.insert(id, edit);
        }
    }
    for (QWidget* w : std::as_const(oldSegs)) {
        w->hide();
        w->deleteLater();
    }
    for (QWidget* w : std::as_const(oldSliders)) {
        w->hide();
        w->deleteLater();
    }
    for (QWidget* w : std::as_const(oldFields)) {
        w->hide();
        w->deleteLater();
    }
    relayout();
    if (!keepScroll)
        scrollTo(0.0, false);
    placeControls();
}

void EditorForm::relayout() {
    m_rects.clear();
    const qreal w = width() - 22.0; // sitio para la barra de desplazamiento
    qreal y = 2.0;
    for (int i = 0; i < m_rows.size(); ++i) {
        const EditorFormRow& row = m_rows.at(i);
        qreal h = 50.0;
        switch (row.kind) {
        case EditorFormRow::Title:
            h = i == 0 ? 33.0 : 45.0;
            break;
        case EditorFormRow::Note:
            h = 25.0 + QFontMetricsF(editorFont(13.0)).boundingRect(QRectF(0, 0, w - 32.0, 1000.0),
                                                                   Qt::TextWordWrap, row.text).height();
            break;
        case EditorFormRow::Gap: h = 18.0; break;
        case EditorFormRow::Picture: h = row.height > 0.0 ? row.height : 212.0; break;
        case EditorFormRow::Segments: h = row.text.isEmpty() ? 40.0 : 50.0; break;
        case EditorFormRow::Tiles: {
            const int lines = (int(row.options.size()) + row.columns - 1) / row.columns;
            h = lines * (tileHeight(row) + kTileGap) - kTileGap;
            break;
        }
        default: break;
        }
        if (row.half && i > 0 && m_rows.at(i - 1).half && m_rects.constLast().left() == 0.0) {
            m_rects.append(QRectF(w * 0.5, m_rects.constLast().top(), w * 0.5, h));
            continue;
        }
        m_rects.append(QRectF(0.0, y, row.half ? w * 0.5 : w, h));
        y += h;
    }
    setContentHeight(y + 18.0);
}

void EditorForm::resizeEvent(QResizeEvent* e) {
    EditorScrollView::resizeEvent(e);
    relayout();
    placeControls();
}

QRectF EditorForm::rowRect(const QString& id) const {
    for (int i = 0; i < m_rows.size(); ++i)
        if (m_rows.at(i).id == id)
            return m_rects.at(i);
    return {};
}

QRectF EditorForm::tileRect(const QString& id, int tile) const {
    for (int i = 0; i < m_rows.size(); ++i)
        if (m_rows.at(i).id == id)
            return tileRect(i, tile);
    return {};
}

qreal EditorForm::segmentsWidth(const EditorFormRow& row, qreal rowWidth) const {
    if (row.text.isEmpty())
        return rowWidth;
    return std::min(rowWidth * 0.63, row.options.size() >= 4 ? 372.0 : 270.0);
}

void EditorForm::placeControls() {
    for (int i = 0; i < m_rows.size(); ++i) {
        const EditorFormRow& row = m_rows.at(i);
        const QRectF r = m_rects.at(i).translated(0.0, -offset());
        if (row.kind == EditorFormRow::Segments) {
            EditorSegControl* s = m_segs.value(row.id);
            const bool bare = row.text.isEmpty();
            const qreal w = segmentsWidth(row, r.width());
            s->setGeometry(QRectF(r.right() - w - (bare ? 0.0 : 16.0), r.center().y() - (bare ? 20.0 : 18.0),
                                  w, bare ? 40.0 : 36.0).toRect());
            s->show();
        } else if (row.kind == EditorFormRow::Slider) {
            EditorSlider* s = m_sliders.value(row.id);
            const qreal w = r.width() * 0.45;
            s->setGeometry(QRectF(r.right() - w - 72.0, r.center().y() - s->height() * 0.5, w, s->height()).toRect());
            s->show();
        } else if (row.kind == EditorFormRow::Field) {
            EditorLineEdit* edit = m_fields.value(row.id);
            const qreal w = r.width() * 0.68;
            edit->setGeometry(QRectF(r.right() - w - 8.0, r.center().y() - 18.0, w, 36.0).toRect());
            edit->show();
        }
    }
}

QRectF EditorForm::tileRect(int row, int tile) const {
    const QRectF r = m_rects.at(row);
    const int cols = m_rows.at(row).columns;
    const qreal w = (r.width() - (cols - 1) * kTileGap) / cols, h = tileHeight(m_rows.at(row));
    return {r.left() + (tile % cols) * (w + kTileGap), r.top() + (tile / cols) * (h + kTileGap), w, h};
}

QRectF EditorForm::numberRect(int row, int number) const {
    const QRectF r = m_rects.at(row);
    const int count = int(m_rows.at(row).options.size());
    const qreal step = std::min(44.0, (r.width() - 120.0) / std::max(1, count));
    return {r.right() - 16.0 - (count - number) * step + (step - 36.0), r.center().y() - 17.0, 36.0, 34.0};
}

QRectF EditorForm::photoRect(int row, int part) const {
    const QRectF r = m_rects.at(row);
    const QFontMetricsF fm(editorFont(15.0, QFont::Medium));
    const qreal last = fm.horizontalAdvance(m_rows.at(row).on ? kPhotoRemove : kPhotoPick) + 32.0;
    const QRectF word(r.right() - last, r.top(), last, r.height());
    if (!m_rows.at(row).on)
        return part == 0 ? word : QRectF();
    return part == 1 ? word : QRectF(word.left() - 52.0, r.center().y() - 16.0, 52.0, 32.0);
}

void EditorForm::paintTiles(QPainter& p, int index) {
    const EditorFormRow& row = m_rows.at(index);
    for (int i = 0; i < row.options.size(); ++i) {
        const QRectF r = tileRect(index, i);
        const bool on = i == row.index;
        p.setPen(Qt::NoPen);
        p.setBrush(!on && m_hover == index + kTileBase * (i + 1) ? m_pal.fill1 : m_pal.subtle);
        p.drawRoundedRect(r, 16.0, 16.0);
        if (on) {
            p.setPen(QPen(m_pal.selectionBlue, 2.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r.adjusted(1.0, 1.0, -1.0, -1.0), 15.0, 15.0);
        }
        p.save();
        row.tile(p, r.adjusted(8.0, 8.0, -8.0, row.options.at(i).isEmpty() ? -8.0 : -28.0), i, m_pal);
        p.restore();
        p.setFont(editorFont(13.0, on ? QFont::DemiBold : QFont::Medium));
        p.setPen(on ? m_pal.text : m_pal.text2);
        p.drawText(QRectF(r.left(), r.bottom() - 26.0, r.width(), 20.0), Qt::AlignCenter,
                   p.fontMetrics().elidedText(row.options.at(i), Qt::ElideRight, int(r.width()) - 12));
    }
}

void EditorForm::paintContent(QPainter& p, const QRectF& visible) {
    for (int i = 0; i < m_rows.size(); ++i) {
        const EditorFormRow& row = m_rows.at(i);
        const QRectF r = m_rects.at(i);
        const bool bare = row.kind == EditorFormRow::Segments && row.text.isEmpty();
        // Tarjeta del grupo: se dibuja entera al llegar a su primera fila.
        const auto grouped = [this](int k) {
            return k >= 0 && k < m_rows.size() && inCard(m_rows.at(k).kind)
                && !(m_rows.at(k).kind == EditorFormRow::Segments && m_rows.at(k).text.isEmpty());
        };
        if (grouped(i) && !grouped(i - 1)) {
            int last = i;
            while (grouped(last + 1))
                ++last;
            QRectF card = r.united(m_rects.at(last));
            card.setRight(width() - 22.0);
            if (card.intersects(visible)) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.subtle);
                p.drawRoundedRect(card, 18.0, 18.0);
            }
        }
        if (!r.intersects(visible) || bare)
            continue;
        const qreal alpha = row.enabled ? 1.0 : 0.4;
        p.setOpacity(alpha);
        if (grouped(i)) {
            const bool tappable = row.kind == EditorFormRow::Check || row.kind == EditorFormRow::Link
                || row.kind == EditorFormRow::Action || row.kind == EditorFormRow::Pick
                || row.kind == EditorFormRow::Switch;
            if (tappable && m_hover == i) {
                QPainterPath path;
                const qreal top = grouped(i - 1) ? 0.0 : 18.0;
                const qreal bottom = grouped(i + 1) ? 0.0 : 18.0;
                path.addRoundedRect(r, 18.0, 18.0);
                if (top == 0.0)
                    path.addRect(QRectF(r.left(), r.top(), r.width(), 20.0));
                if (bottom == 0.0)
                    path.addRect(QRectF(r.left(), r.bottom() - 20.0, r.width(), 20.0));
                path.setFillRule(Qt::WindingFill);
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.hover);
                p.drawPath(path.simplified());
            }
            if (grouped(i - 1) && !(row.half && (i == 1 || !grouped(i - 2)))) {
                p.setPen(QPen(m_pal.sep, 1.0));
                p.drawLine(QPointF(r.left() + 16.0, r.top()), QPointF(r.right() - (row.half && r.left() == 0.0 ? 16.0 : 0.0), r.top()));
            }
        }
        const QRectF in = r.adjusted(16.0, 0.0, -16.0, 0.0);
        const auto rowText = [&](const QRectF& box) {
            p.setFont(editorFont(15.0, QFont::Medium));
            p.setPen(row.kind == EditorFormRow::Pick && row.on ? m_pal.selectionBlue : m_pal.text);
            p.drawText(box, Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(row.text, Qt::ElideRight, int(box.width())));
        };
        const auto rightText = [&](qreal right) {
            p.setFont(editorTabularFont(15.0, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(QRectF(in.left(), r.top(), right - in.left(), r.height()), Qt::AlignRight | Qt::AlignVCenter,
                       row.value);
        };
        switch (row.kind) {
        case EditorFormRow::Title:
            p.setFont(editorFont(13.0, QFont::DemiBold));
            p.setPen(m_pal.text2);
            p.drawText(in.adjusted(0.0, 0.0, 0.0, -7.0), Qt::AlignLeft | Qt::AlignBottom, row.text);
            break;
        case EditorFormRow::Note:
            p.setFont(editorFont(13.0, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(in.adjusted(0.0, 7.0, 0.0, 0.0), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, row.text);
            break;
        case EditorFormRow::Gap:
            break;
        case EditorFormRow::Tiles:
            paintTiles(p, i);
            break;
        case EditorFormRow::Picture:
            p.save();
            row.tile(p, r, 0, m_pal);
            p.restore();
            break;
        case EditorFormRow::Field:
            rowText(in.adjusted(0.0, 0.0, -in.width() * 0.68, 0.0));
            break;
        case EditorFormRow::Check: {
            rowText(in.adjusted(0.0, 0.0, -80.0, 0.0));
            rightText(in.right() - 28.0);
            if (row.on) {
                p.setPen(QPen(m_pal.selectionBlue, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p.setBrush(Qt::NoBrush);
                const QPointF c(in.right() - 8.0, r.center().y());
                p.drawPolyline(QPolygonF{c + QPointF(-6.5, 0.5), c + QPointF(-2.0, 5.0), c + QPointF(6.5, -5.0)});
            }
            break;
        }
        case EditorFormRow::Switch: {
            rowText(in.adjusted(0.0, 0.0, -66.0, 0.0));
            const qreal t = row.id == m_flipId ? (row.on ? m_flip : 1.0 - m_flip) : (row.on ? 1.0 : 0.0);
            const QRectF track(in.right() - 51.0, r.center().y() - 15.5, 51.0, 31.0);
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.fill2);
            p.drawRoundedRect(track, 15.5, 15.5);
            QColor on = m_pal.selectionBlue;
            on.setAlphaF(float(std::clamp(t, 0.0, 1.0)));
            p.setBrush(on);
            p.drawRoundedRect(track, 15.5, 15.5);
            paintEditorKnob(p, QPointF(track.left() + 15.5 + 20.0 * t, track.center().y()), 13.5);
            break;
        }
        case EditorFormRow::Info:
            rowText(in.adjusted(0.0, 0.0, -in.width() * 0.6, 0.0));
            rightText(in.right());
            break;
        case EditorFormRow::Link:
            rowText(in.adjusted(0.0, 0.0, -in.width() * 0.45, 0.0));
            rightText(in.right() - 20.0);
            if (row.tile) {
                const qreal value = p.fontMetrics().horizontalAdvance(row.value);
                p.save();
                row.tile(p, QRectF(in.right() - 20.0 - value - 30.0, r.center().y() - 10.0, 20.0, 20.0), 0, m_pal);
                p.restore();
            }
            paintUiIcon(&p, QRectF(in.right() - 13.0, r.center().y() - 6.5, 13.0, 13.0), row.on ? QStringLiteral("chevD") : QStringLiteral("chevR"),
                        m_pal.text2);
            break;
        case EditorFormRow::Pick: {
            rowText(in.adjusted(0.0, 0.0, -in.width() * 0.45, 0.0));
            rightText(in.right() - 20.0);
            p.setPen(QPen(m_pal.text2, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            const QPointF c(in.right() - 6.0, r.center().y());
            for (const qreal way : {-1.0, 1.0})
                p.drawPolyline(QPolygonF{c + QPointF(-3.5, way * 2.5), c + QPointF(0.0, way * 6.0), c + QPointF(3.5, way * 2.5)});
            break;
        }
        case EditorFormRow::Numbers:
            rowText(in.adjusted(0.0, 0.0, numberRect(i, 0).left() - in.right() - 12.0, 0.0));
            p.setFont(editorTabularFont(14.0, QFont::DemiBold));
            for (int n = 0; n < row.options.size(); ++n) {
                const bool on = n == row.index;
                p.setPen(Qt::NoPen);
                p.setBrush(on ? m_pal.selectionBlue : (m_hover == i + kTileBase * (n + 1) ? m_pal.fill2 : m_pal.fill1));
                p.drawRoundedRect(numberRect(i, n), 10.0, 10.0);
                p.setPen(on ? QColor(Qt::white) : m_pal.text2);
                p.drawText(numberRect(i, n), Qt::AlignCenter, row.options.at(n));
            }
            break;
        case EditorFormRow::Swatches:
            rowText(in.adjusted(0.0, 0.0, numberRect(i, 0).left() - in.right() - 12.0, 0.0));
            for (int n = 0; n < row.options.size(); ++n) {
                QRectF dot(0.0, 0.0, 30.0, 30.0);
                dot.moveCenter(numberRect(i, n).center());
                if (n == row.index || m_hover == i + kTileBase * (n + 1)) {
                    p.setPen(n == row.index ? QPen(m_pal.selectionBlue, 2.0) : QPen(m_pal.fill2, 2.0));
                    p.setBrush(Qt::NoBrush);
                    p.drawEllipse(dot.adjusted(-4.0, -4.0, 4.0, 4.0));
                }
                p.save();
                row.tile(p, dot, n, m_pal);
                p.restore();
            }
            break;
        case EditorFormRow::Slider:
            rowText(in.adjusted(0.0, 0.0, -in.width() * 0.6, 0.0));
            rightText(in.right());
            break;
        case EditorFormRow::Segments: {
            rowText(in.adjusted(0.0, 0.0, -segmentsWidth(row, r.width()) - 14.0, 0.0));
            break;
        }
        case EditorFormRow::Key: {
            rowText(in.adjusted(0.0, 0.0, -140.0, 0.0));
            const bool fixed = row.id.isEmpty(); // las que no se cambian van más pequeñas
            p.setFont(editorFont(fixed ? 13.0 : 14.0, QFont::DemiBold));
            const qreal w = std::max(fixed ? 0.0 : 38.0, p.fontMetrics().horizontalAdvance(row.value) + (fixed ? 20.0 : 24.0));
            const qreal h = fixed ? 26.0 : 32.0;
            const QRectF cap(in.right() - w, r.center().y() - h * 0.5, w, h);
            p.setPen(Qt::NoPen);
            p.setBrush(row.on ? m_pal.selectionBlue : (m_hover == i ? m_pal.fill2 : m_pal.fill1));
            p.drawRoundedRect(cap, fixed ? 8.0 : 10.0, fixed ? 8.0 : 10.0);
            p.setPen(row.on ? QColor(Qt::white) : m_pal.text);
            p.drawText(cap, Qt::AlignCenter, row.value);
            break;
        }
        case EditorFormRow::Photo: {
            rowText(in.adjusted(0.0, 0.0, -in.width() * 0.45, 0.0));
            p.setFont(editorFont(15.0, QFont::Medium));
            p.setPen(m_hover == i + kTileBase * (row.on ? 2 : 1) ? m_pal.text : m_pal.accentText);
            p.drawText(photoRect(i, row.on ? 1 : 0), Qt::AlignCenter, row.on ? kPhotoRemove : kPhotoPick);
            if (row.on) {
                const QRectF thumb = photoRect(i, 0);
                QPainterPath shape;
                shape.addRoundedRect(thumb, 8.0, 8.0);
                QRectF part(QPointF(), thumb.size().scaled(row.picture.size(), Qt::KeepAspectRatio));
                part.moveCenter(QRectF(row.picture.rect()).center());
                p.save();
                p.setRenderHint(QPainter::SmoothPixmapTransform, true);
                p.setClipPath(shape);
                p.drawPixmap(thumb, row.picture, part);
                p.restore();
                p.setPen(QPen(m_hover == i + kTileBase ? m_pal.accent : m_pal.sep, m_hover == i + kTileBase ? 2.0 : 1.0));
                p.setBrush(Qt::NoBrush);
                p.drawPath(shape);
            }
            break;
        }
        case EditorFormRow::Action:
            p.setFont(editorFont(15.0, QFont::Medium));
            p.setPen(row.on ? m_pal.danger : m_pal.selectionBlue);
            p.drawText(in, Qt::AlignLeft | Qt::AlignVCenter, row.text);
            break;
        }
        p.setOpacity(1.0);
    }
}

int EditorForm::itemAt(const QPointF& pos) const {
    for (int i = 0; i < m_rows.size(); ++i) {
        if (!m_rects.at(i).contains(pos))
            continue;
        const EditorFormRow& row = m_rows.at(i);
        if (!row.enabled)
            return -1;
        switch (row.kind) {
        case EditorFormRow::Check:
        case EditorFormRow::Switch:
        case EditorFormRow::Link:
        case EditorFormRow::Action:
        case EditorFormRow::Pick:
            return i;
        case EditorFormRow::Numbers:
        case EditorFormRow::Swatches:
            for (int n = 0; n < row.options.size(); ++n)
                if (numberRect(i, n).adjusted(-4.0, -8.0, 4.0, 8.0).contains(pos))
                    return i + kTileBase * (n + 1);
            return -1;
        case EditorFormRow::Picture:
            return row.on ? i : -1;
        case EditorFormRow::Key:
            return row.id.isEmpty() ? -1 : i;
        case EditorFormRow::Photo:
            for (int part = 0; part < 2; ++part)
                if (photoRect(i, part).contains(pos))
                    return i + kTileBase * (part + 1);
            return -1;
        case EditorFormRow::Tiles:
            for (int tile = 0; tile < row.options.size(); ++tile)
                if (tileRect(i, tile).contains(pos))
                    return i + kTileBase * (tile + 1);
            return -1;
        default:
            return -1;
        }
    }
    return -1;
}

void EditorForm::mousePressEvent(QMouseEvent* e) {
    const QPointF pos = e->position() + QPointF(0.0, offset());
    const int i = e->button() == Qt::LeftButton ? itemAt(pos) : -1;
    if (i < 0 || i >= kTileBase || m_rows.at(i).kind != EditorFormRow::Picture) {
        EditorScrollView::mousePressEvent(e);
        return;
    }
    e->accept();
    m_dragId = m_rows.at(i).id;
    emit pictureDragged(QString(m_dragId), pos - m_rects.at(i).topLeft(), DragPhase::Begin);
}

void EditorForm::mouseMoveEvent(QMouseEvent* e) {
    if (m_dragId.isEmpty())
        EditorScrollView::mouseMoveEvent(e);
    else
        emit pictureDragged(QString(m_dragId), e->position() + QPointF(0.0, offset()) - rowRect(m_dragId).topLeft(), DragPhase::Move);
}

void EditorForm::mouseReleaseEvent(QMouseEvent* e) {
    if (m_dragId.isEmpty()) {
        EditorScrollView::mouseReleaseEvent(e);
        return;
    }
    const QPointF at = e->position() + QPointF(0.0, offset()) - rowRect(m_dragId).topLeft();
    emit pictureDragged(std::exchange(m_dragId, {}), at, DragPhase::End);
}

void EditorForm::itemTapped(int index) {
    if (index >= kTileBase) {
        const QString id = m_rows.at(index % kTileBase).id;
        emit segmentPicked(id, index / kTileBase - 1);
        return;
    }
    EditorFormRow& row = m_rows[index];
    const QString id = row.id; // quien recibe la señal puede cambiar las filas
    if (row.kind != EditorFormRow::Switch) {
        emit tapped(id);
        return;
    }
    row.on = !row.on;
    const bool on = row.on;
    m_flipId = id;
    if (!m_flipAnim) {
        m_flipAnim = new QVariantAnimation(this);
        m_flipAnim->setDuration(tokens::motion::Slide);
        m_flipAnim->setEasingCurve(tokens::motion::easeOut());
        m_flipAnim->setStartValue(0.0);
        m_flipAnim->setEndValue(1.0);
        connect(m_flipAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            m_flip = v.toReal();
            update();
        });
    }
    m_flipAnim->stop();
    m_flip = 0.0;
    m_flipAnim->start();
    emit toggled(id, on);
}

// ---------------- EditorSheet ----------------

namespace {
class SheetCard : public EditorGlassCard {
public:
    explicit SheetCard(QWidget* parent) : EditorGlassCard(parent) {}
    QString title;
    int titleCenter = -1; // sin fijar, al medio de la tarjeta

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        paintSheetPanel(p, QRectF(rect()), cornerRadius(), m_pal.panel, isDark());
        p.setFont(editorFont(16.0, QFont::DemiBold));
        p.setPen(m_pal.text);
        p.drawText(QRectF((titleCenter < 0 ? width() * 0.5 : titleCenter) - 200.0, 0.0, 400.0, 62.0), Qt::AlignCenter, title);
    }
};
} // namespace

EditorSheet::EditorSheet(const QSize& size, const QString& title, const QString& action, bool cancel, QWidget* parent)
    : QWidget(parent),
      m_size(size) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    m_pal = editorPaletteFor(false);
    hide();

    m_card = new SheetCard(this);
    m_card->setCornerRadius(tokens::radius::Window);
    setSheetTitle(title);
    if (cancel) {
        m_cancelBtn = new EditorPillButton(QStringLiteral("Cancelar"), false, m_card);
        connect(m_cancelBtn, &EditorPillButton::clicked, this, &EditorSheet::closeSheet);
    }
    m_actionBtn = new EditorPillButton(action, true, m_card);
    connect(m_actionBtn, &EditorPillButton::clicked, this, &EditorSheet::accepted);
}

void EditorSheet::setSheetTitle(const QString& title) {
    static_cast<SheetCard*>(m_card)->title = title;
    m_card->update();
}

void EditorSheet::setTitleCenter(int x) {
    static_cast<SheetCard*>(m_card)->titleCenter = x;
    m_card->update();
}

void EditorSheet::openSheet() {
    layoutCard();
    show();
    raise();
    setFocus();
    playEntry(m_card, [this](qreal t) {
        m_veil = t;
        update();
    });
}

void EditorSheet::setImeBottomInset(int px) {
    const int next = std::max(0, px);
    if (m_imeBottomPx == next)
        return;
    m_imeBottomPx = next;
    if (isVisible()) {
        layoutCard();
        update();
    }
}

void EditorSheet::closeSheet() {
    m_imeBottomPx = 0;
    playExit(this);
    hide();
    emit closed();
}

void EditorSheet::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    m_card->applyEditorTheme(dark);
    if (m_cancelBtn)
        m_cancelBtn->applyEditorTheme(dark);
    m_actionBtn->applyEditorTheme(dark);
    update();
}

void EditorSheet::layoutCard() {
    if (tabletUi() && m_size.width() >= 800) { // en la tableta, a pantalla completa
        m_card->setCornerRadius(0.0);
        m_card->setFixedSize(size());
        m_card->move(0, 0);
        const int w = std::min(1000, width()), left = (width() - w) / 2;
        if (m_cancelBtn)
            m_cancelBtn->move(18, 12);
        m_actionBtn->move(width() - 18 - m_actionBtn->width(), 12);
        layoutBody(QRect(left, kHeader, w, std::max(200, height() - kHeader - m_imeBottomPx)));
        return;
    }
    const int availH = std::max(240, height() - m_imeBottomPx);
    const QSize s(std::min(m_size.width(), std::max(320, width() - 24)),
                  std::min(m_size.height(), std::max(220, availH - 32)));
    m_card->setFixedSize(s);
    m_card->move((width() - s.width()) / 2, std::max(12, (availH - s.height()) / 2));
    if (m_cancelBtn)
        m_cancelBtn->move(12, 12);
    m_actionBtn->move(s.width() - 12 - m_actionBtn->width(), 12);
    layoutBody(QRect(0, kHeader, s.width(), s.height() - kHeader));
}

void EditorSheet::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    layoutCard();
}

void EditorSheet::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setOpacity(m_veil);
    p.fillRect(rect(), m_pal.veil);
}

void EditorSheet::mousePressEvent(QMouseEvent* event) {
    m_pressOutside = !m_card->geometry().contains(event->position().toPoint());
}

void EditorSheet::mouseReleaseEvent(QMouseEvent* event) {
    if (std::exchange(m_pressOutside, false) && !m_card->geometry().contains(event->position().toPoint()))
        closeSheet();
}

void EditorSheet::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        closeSheet();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void EditorSheet::tabletEvent(QTabletEvent* event) {
    event->ignore();
}

} // namespace finily
