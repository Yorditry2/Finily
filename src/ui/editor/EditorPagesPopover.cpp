#include "ui/editor/EditorPagesPopover.h"

#include "core/Utils.h"
#include "engine/PdfEngine.h"

#include <QIntValidator>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace finily {

class EditorPagesPopover::List : public EditorScrollView {
public:
    explicit List(QWidget* parent) : EditorScrollView(parent), m_thumbs(this) {
        m_thumbs.setBudgetKb(8 * 1024);
        connect(&m_thumbs, &PageThumbs::ready, this, qOverload<>(&QWidget::update));
    }

    std::function<void(int)> onPicked;

    void load(Source source) {
        m_src = std::move(source);
        m_aspect = 0.0;
        for (int i = 0; i < m_src.count && m_aspect <= 0.0; ++i)
            if (const PageData* page = m_src.page(i))
                m_aspect = std::clamp(aspectOf(*page), 0.45, 2.4);
        if (m_aspect <= 0.0)
            m_aspect = 1.4;
        buildRows();
    }

    qreal pagesHeight() const { return (m_src.count + cols() - 1) / cols() * lineH() + 6.0; }

    void showIndex(bool index) {
        m_index = index;
        const qreal rows = m_rows.isEmpty() ? 0.0 : m_rows.constLast().box.bottom();
        setContentHeight(index ? rows : pagesHeight());
        QRectF at = index ? QRectF() : cell(m_src.current);
        for (const Row& row : std::as_const(m_rows))
            if (index && row.page <= m_src.current && row.page >= 0)
                at = row.box;
        scrollTo(at.center().y() - height() * 0.5, false);
        update();
    }

    void release() {
        m_thumbs.clear();
        m_rows.clear();
        m_src = {};
    }

protected:
    struct Row {
        QString title;
        int page = -1; // -1: título de grupo
        int last = -1; // hasta dónde llega el tema
        QRectF box;
    };
    static constexpr qreal kPadX = 4.0, kGap = 9.0;

    int cols() const { return m_aspect < 1.0 ? 4 : 3; }
    qreal cellW() const { return (width() - 2.0 * kPadX - (cols() - 1) * kGap) / cols(); }
    qreal lineH() const { return cellW() / m_aspect + 4.0 + 18.0 + 10.0; }
    QRectF cell(int i) const {
        return {kPadX + (i % cols()) * (cellW() + kGap), 10.0 + (i / cols()) * lineH(), cellW(), cellW() / m_aspect};
    }
    double aspectOf(const PageData& page) const {
        for (const ImageItem& image : page.images)
            if (image.isPdfPage && image.rect.height() > 1.0)
                return image.rect.width() / image.rect.height();
        const QRectF sheet = page.notesSheetRect.isEmpty() ? sheetRectForPageFormat(m_src.look.format) : page.notesSheetRect;
        return sheet.isEmpty() ? 1.4 : sheet.width() / sheet.height();
    }

    void buildRows() {
        m_rows.clear();
        qreal y = 0.0;
        const auto add = [&](const QString& title, int page, int last) {
            const qreal h = page < 0 ? 34.0 : 48.0;
            m_rows.append({title, page, last, QRectF(0.0, y, width(), h)});
            y += h;
        };
        QList<int> starts = m_src.topics.topic.keys();
        std::sort(starts.begin(), starts.end());
        for (int i = 0; i < starts.size(); ++i) {
            const int from = starts.at(i), to = (i + 1 < starts.size() ? starts.at(i + 1) : m_src.count) - 1;
            const QString title = m_src.topics.topic.value(from);
            if (title != kNotesTopic) {
                add(title, from, to);
                continue;
            }
            add(title, -1, -1);
            for (int p = from; p <= to; ++p)
                add(m_src.topics.sub.value(p, QStringLiteral("Página %1").arg(p + 1)), p, p);
        }
    }

    int itemAt(const QPointF& pos) const override {
        const int n = m_index ? int(m_rows.size()) : m_src.count;
        for (int i = 0; i < n; ++i)
            if (m_index ? m_rows.at(i).page >= 0 && m_rows.at(i).box.contains(pos)
                        : cell(i).adjusted(-kGap / 2, 0.0, kGap / 2, 27.0).contains(pos))
                return i;
        return -1;
    }
    void itemTapped(int i) override { onPicked(m_index ? m_rows.at(i).page : i); }

    // La hoja llena el hueco, recortada si no tiene su forma.
    void paintThumb(QPainter& p, const QRectF& box, int i, qreal radius) {
        const PageData* page = m_src.page(i);
        if (!page)
            return;
        QPainterPath shape;
        shape.addRoundedRect(box, radius, radius);
        p.fillPath(shape, m_pal.fill1);
        const double ar = std::clamp(aspectOf(*page), 0.45, 2.4);
        const QSize px = (QSizeF(ar, 1.0).scaled(cell(0).size(), Qt::KeepAspectRatioByExpanding) * devicePixelRatioF()).toSize();
        const QByteArray key = pageContentKey(*page);
        if (const QPixmap* thumb = m_thumbs.get(key)) {
            const QSizeF part = box.size().scaled(thumb->size(), Qt::KeepAspectRatio);
            p.save();
            p.setClipPath(shape);
            p.drawPixmap(box, *thumb, QRectF(QPointF(thumb->width() - part.width(), thumb->height() - part.height()) * 0.5, part));
            p.restore();
        } else if (m_thumbs.idle() && !m_thumbs.pending(key)) {
            m_thumbs.render(key, *page, m_src.look, px, 0.0);
        }
        p.setPen(QPen(m_pal.sep, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(shape);
    }

    void paintContent(QPainter& p, const QRectF& visible) override {
        if (m_index) {
            paintIndex(p, visible);
            return;
        }
        for (int i = 0; i < m_src.count; ++i) {
            const QRectF c = cell(i);
            if (!c.adjusted(0.0, -4.0, 0.0, 30.0).intersects(visible))
                continue;
            paintThumb(p, c, i, 7.0);
            const bool on = i == m_src.current;
            if (on || i == m_hover) {
                const qreal w = on ? 2.5 : 2.0;
                p.setPen(QPen(on ? m_pal.selectionBlue : m_pal.fill2, w));
                p.drawRoundedRect(c.adjusted(-w / 2, -w / 2, w / 2, w / 2), 7.0 + w / 2, 7.0 + w / 2);
            }
            p.setFont(editorTabularFont(13.0, on ? QFont::DemiBold : QFont::Medium));
            p.setPen(on ? m_pal.selectionBlue : m_pal.text2);
            p.drawText(QRectF(c.left(), c.bottom() + 4.0, c.width(), 18.0), Qt::AlignCenter, QString::number(i + 1));
        }
    }

    void paintIndex(QPainter& p, const QRectF& visible) {
        if (m_rows.isEmpty()) {
            p.setFont(editorFont(15.0, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(QRectF(12.0, 36.0, width() - 24.0, 80.0), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
                       QStringLiteral("Ponle nombre a una página en la vista grande y aparecerá aquí."));
            return;
        }
        for (int i = 0; i < m_rows.size(); ++i) {
            const Row& row = m_rows.at(i);
            const QRectF& r = row.box;
            if (!r.intersects(visible))
                continue;
            if (row.page < 0) {
                p.setFont(editorFont(13.0, QFont::DemiBold));
                p.setPen(m_pal.text2);
                p.drawText(r.adjusted(10.0, 12.0, 0.0, -4.0), Qt::AlignLeft | Qt::AlignVCenter, row.title);
                continue;
            }
            const bool on = m_src.current >= row.page && m_src.current <= row.last;
            if (on || i == m_hover) {
                p.setPen(Qt::NoPen);
                p.setBrush(on ? m_pal.fill2 : m_pal.fill1);
                p.drawRoundedRect(r, 14.0, 14.0);
            }
            paintThumb(p, QRectF(6.0, r.center().y() - 17.0, 58.0, 34.0), row.page, 6.0);
            p.setFont(editorTabularFont(13.0, on ? QFont::DemiBold : QFont::Medium));
            p.setPen(m_pal.text2);
            const QString number = QString::number(row.page + 1);
            p.drawText(r.adjusted(0.0, 0.0, -12.0, 0.0), Qt::AlignRight | Qt::AlignVCenter, number);
            const QRectF t = r.adjusted(76.0, 0.0, -24.0 - p.fontMetrics().horizontalAdvance(number), 0.0);
            p.setFont(editorFont(14.0, on ? QFont::DemiBold : QFont::Medium));
            p.setPen(m_pal.text);
            p.drawText(t, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(row.title, Qt::ElideRight, int(t.width())));
        }
    }

private:
    PageThumbs m_thumbs;
    Source m_src;
    QVector<Row> m_rows;
    double m_aspect = 1.4;
    bool m_index = false;
};

EditorPagesPopover::EditorPagesPopover(QWidget* parent)
    : EditorGlassCard(parent) {
    m_list = new List(this);
    m_list->onPicked = [this](int page) { emit picked(page); };
    m_seg = new EditorSegControl(this);
    m_seg->setFixedHeight(36);
    m_seg->setOptions({QStringLiteral("Páginas"), QStringLiteral("Índice")});
    connect(m_seg, &EditorSegControl::currentIndexChanged, this, [this](int i) { m_list->showIndex(i == 1); });
    m_addOne = new EditorChipButton(tr("Nueva página"), this);
    m_addOne->setIcon(QStringLiteral("plus"));
    connect(m_addOne, &EditorChipButton::clicked, this, [this] { emit addRequested(1); });
    m_addMany = new EditorChipButton(tr("Varias"), this);
    connect(m_addMany, &EditorChipButton::clicked, this, [this] { offerCounts(true); });
    for (const int count : {2, 3, 5, 10, 20}) {
        auto* chip = new EditorChipButton(QStringLiteral("+%1").arg(count), this);
        connect(chip, &EditorChipButton::clicked, this, [this, count] { emit addRequested(count); });
        m_counts.append(chip);
    }
    m_edit = new EditorSearchField(QStringLiteral("Ir a la página"), this);
    m_edit->setFixedHeight(40);
    m_edit->setLook(14.0, 0.0, 13);
    m_edit->setValidator(new QIntValidator(1, 99999, m_edit));
    connect(m_edit, &QLineEdit::returnPressed, this, &EditorPagesPopover::jump);
    m_expandBtn = new EditorIconButton(QStringLiteral("expand"), QStringLiteral("ui"), this);
    m_expandBtn->setFixedSize(38, 38);
    m_expandBtn->setIconSizePx(20.0);
    connect(m_expandBtn, &EditorIconButton::clicked, this, [this] {
        if (m_canExpand)
            emit expandRequested();
        else
            emit otherDocumentRequested();
    });
    hide();
}

void EditorPagesPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_list->applyEditorTheme(dark);
    m_seg->applyEditorTheme(dark);
    m_edit->applySearchTheme(dark);
    m_expandBtn->applyEditorTheme(dark);
    for (EditorChipButton* chip : m_counts + QVector<EditorChipButton*>{m_addOne, m_addMany})
        chip->applyEditorTheme(dark);
}

void EditorPagesPopover::load(Source source, int maxHeight) {
    m_count = source.count;
    m_canExpand = source.canExpand;
    m_canAdd = source.canAdd;
    const bool button = m_canExpand || source.canChangeDocument;
    m_expandBtn->setIcon(m_canExpand ? QStringLiteral("expand") : QStringLiteral("docs"));
    m_expandBtn->setToolTip(m_canExpand ? tr("Ver en grande") : tr("Ver otro documento"));
    const int addH = m_canAdd ? 48 : 0;
    constexpr int w = 344 - 16;
    m_list->resize(w, 120);
    m_list->load(std::move(source));
    const int most = std::min({380, (parentWidget() ? parentWidget()->height() : 900) / 2, maxHeight - 108 - addH});
    const int listH = std::max(132, std::min(most, int(std::ceil(m_list->pagesHeight())))); // con pocas hojas, ni un hueco de más
    setFixedSize(w + 16, listH + 108 + addH);
    m_seg->setGeometry(8, 8, w, 36);
    m_list->setGeometry(8, 52, w, listH);
    const int addY = 60 + listH;
    m_addOne->setGeometry(8, addY, w - 98, 40);
    m_addMany->setGeometry(8 + w - 92, addY, 92, 40);
    const int each = (w - 6 * int(m_counts.size() - 1)) / int(m_counts.size());
    for (int i = 0; i < m_counts.size(); ++i)
        m_counts.at(i)->setGeometry(8 + i * (each + 6), addY, each, 40);
    offerCounts(false);
    m_edit->clear();
    m_edit->setGeometry(8, addY + addH, button ? w - 44 : w, 40);
    m_expandBtn->setVisible(button);
    m_expandBtn->move(8 + w - 38, addY + addH + 1);
    m_list->showIndex(m_seg->currentIndex() == 1);
}

void EditorPagesPopover::offerCounts(bool on) {
    m_addOne->setVisible(m_canAdd && !on);
    m_addMany->setVisible(m_canAdd && !on);
    for (EditorChipButton* chip : std::as_const(m_counts))
        chip->setVisible(m_canAdd && on);
}

void EditorPagesPopover::jump() {
    const int page = m_edit->text().toInt();
    if (page >= 1 && page <= m_count)
        emit picked(page - 1);
    else
        m_edit->selectAll();
}

void EditorPagesPopover::hideEvent(QHideEvent* event) {
    EditorGlassCard::hideEvent(event);
    m_list->release();
}

} // namespace finily
