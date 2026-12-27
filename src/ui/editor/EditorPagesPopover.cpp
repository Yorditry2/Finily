#include "ui/editor/EditorPagesPopover.h"

#include "core/Utils.h"
#include "engine/PdfEngine.h"
#include "ui/UiIcons.h"

#include <QIntValidator>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace finily {

class EditorPagesPopover::List : public EditorScrollView {
public:
    explicit List(QWidget* parent) : EditorScrollView(parent), m_thumbs(this) {
        m_thumbs.setBudgetKb(8 * 1024);
        setProperty("longPressMenu", true);
        connect(&m_thumbs, &PageThumbs::ready, this, qOverload<>(&QWidget::update));
    }

    std::function<void(int)> onPicked;
    std::function<void(int, const QPoint&)> onMenu;
    std::function<void()> onChosen; // cambió lo elegido para eliminar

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

    void showIndex(bool index, bool keep = false) {
        m_index = index;
        m_hover = -1;
        const qreal rows = m_rows.isEmpty() ? 0.0 : m_rows.constLast().box.bottom();
        const qreal before = offset();
        setContentHeight(index ? rows : pagesHeight());
        if (keep) {
            const QRectF now = cell(m_src.current);
            const bool moved = m_shown != m_src.current; // hoja nueva o cambiada: que se vea
            m_shown = m_src.current;
            const bool away = now.top() < before || now.bottom() > before + height();
            scrollTo(tabletUi() && moved && away ? now.center().y() - height() * 0.5 : before, false);
            update();
            return;
        }
        m_shown = m_src.current;
        QRectF at = index ? QRectF() : cell(m_src.current);
        for (const Row& row : std::as_const(m_rows))
            if (index && row.page <= m_src.current && row.page >= 0)
                at = row.box;
        scrollTo(at.center().y() - height() * 0.5, false);
        update();
    }

    // Eligiendo cuáles eliminar; empieza por `first` o por la página en la que estás.
    void setChoosing(bool on, int first = -1) {
        m_choosing = on;
        m_chosen = on ? QSet<int>{first < 0 ? m_src.current : first} : QSet<int>{};
        update();
    }
    QVector<int> chosen() const {
        QVector<int> pages(m_chosen.cbegin(), m_chosen.cend());
        std::sort(pages.begin(), pages.end());
        return pages;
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
    static constexpr qreal kPadX = 4.0, kGap = 9.0, kBar = 6.0; // sitio para la barra de desplazamiento

    int cols() const { return tabletUi() ? 1 : m_aspect < 1.0 ? 4 : 3; }
    qreal cellW() const { return (width() - 2.0 * kPadX - kBar - (cols() - 1) * kGap) / cols(); }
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
    void itemTapped(int i) override {
        if (!m_choosing) {
            onPicked(m_index ? m_rows.at(i).page : i);
            return;
        }
        if (!m_chosen.remove(i))
            m_chosen.insert(i);
        update();
        onChosen();
    }

    void itemMenu(int i) override {
        if (!m_choosing && m_src.canAdd)
            onMenu(m_index ? m_rows.at(i).page : i, m_pressAt);
    }
    void mousePressEvent(QMouseEvent* e) override {
        m_pressAt = e->globalPosition().toPoint();
        EditorScrollView::mousePressEvent(e);
    }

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
            const bool on = m_choosing ? m_chosen.contains(i) : i == m_src.current;
            if (on || i == m_hover) {
                const qreal w = on ? 2.5 : 2.0;
                p.setPen(QPen(on ? m_pal.selectionBlue : m_pal.fill2, w));
                p.drawRoundedRect(c.adjusted(-w / 2, -w / 2, w / 2, w / 2), 7.0 + w / 2, 7.0 + w / 2);
            }
            if (m_choosing && on) {
                const QRectF mark(c.right() - 25.0, c.bottom() - 25.0, 20.0, 20.0);
                p.setPen(QPen(Qt::white, 1.5));
                p.setBrush(m_pal.selectionBlue);
                p.drawEllipse(mark);
                paintUiIcon(&p, mark.adjusted(4.0, 4.0, -4.0, -4.0), QStringLiteral("check"), Qt::white);
                p.setBrush(Qt::NoBrush);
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
    int m_shown = -1; // la última que se dejó a la vista
    bool m_index = false;
    bool m_choosing = false;
    QSet<int> m_chosen;
    QPoint m_pressAt; // donde sale el menú
};

EditorPagesPopover::EditorPagesPopover(QWidget* parent)
    : EditorGlassCard(parent), m_strip(tabletUi()) {
    if (m_strip) {
        setProperty("edgeStrip", true);
        setCornerRadius(0.0);
    }
    m_list = new List(this);
    m_list->onPicked = [this](int page) { emit picked(page); };
    m_list->onMenu = [this](int page, const QPoint& at) { emit menuRequested(page, at); };
    m_list->onChosen = [this] { showChosen(); };
    m_seg = new EditorSegControl(this);
    m_seg->setFixedHeight(40);
    m_seg->setOptions({QStringLiteral("Páginas"), QStringLiteral("Índice")});
    connect(m_seg, &EditorSegControl::currentIndexChanged, this, [this](int i) {
        if (i == 1 && m_cancel->isVisible())
            showFoot(Foot::Go); // se elige sobre las miniaturas
        m_list->showIndex(i == 1);
    });
    const auto round = [this](const QString& icon, const QString& tip, auto fn) {
        auto* button = new EditorIconButton(icon, QStringLiteral("ui"), this);
        button->setFixedSize(40, 40);
        button->setIconSizePx(19.0);
        button->setRound(true);
        button->setToolTip(tip);
        connect(button, &EditorIconButton::clicked, this, fn);
        return button;
    };
    m_expandBtn = round(QStringLiteral("expand"), {}, [this] {
        if (m_canExpand)
            emit expandRequested();
        else
            emit otherDocumentRequested();
    });
    m_edit = new EditorSearchField(QStringLiteral("Ir a la página"), this);
    m_edit->setFixedHeight(40);
    m_edit->setLook(16.0, 0.0, 20);
    m_edit->setValidator(new QIntValidator(1, 99999, m_edit));
    connect(m_edit, &QLineEdit::returnPressed, this, &EditorPagesPopover::jump);
    m_trash = round(QStringLiteral("trash"), tr("Eliminar páginas"), [this] { choosePages(-1); });
    m_add = round(QStringLiteral("plus"), tr("Agregar páginas"), [this] {
        if (m_strip)
            emit addRequested(1);
        else
            showFoot(Foot::Add);
    });

    m_back = round(QStringLiteral("x"), tr("Cancelar"), [this] { showFoot(Foot::Go); });
    m_number = new EditorLineEdit(this);
    m_number->setFixedHeight(40);
    m_number->setAlignment(Qt::AlignCenter);
    m_number->setFont(editorTabularFont(16.0, QFont::DemiBold));
    m_number->setValidator(new QIntValidator(1, 100, m_number)); // el tope de insertBlankPages
    connect(m_number, &QLineEdit::textChanged, this, &EditorPagesPopover::showCount);
    // Sobre los extremos del campo.
    m_less = round(QStringLiteral("minus"), {}, [this] { stepCount(-1); });
    m_more = round(QStringLiteral("plus"), {}, [this] { stepCount(1); });
    m_addBtn = new EditorPillButton(tr("Agregar"), true, this);
    const auto add = [this] {
        if (m_number->hasAcceptableInput())
            emit addRequested(m_number->text().toInt());
    };
    connect(m_number, &QLineEdit::returnPressed, this, add);
    connect(m_addBtn, &EditorPillButton::clicked, this, add);

    m_cancel = new EditorPillButton(tr("Cancelar"), false, this);
    connect(m_cancel, &EditorPillButton::clicked, this, [this] { showFoot(Foot::Go); });
    m_delete = new EditorPillButton({}, false, this);
    m_delete->setDanger(true);
    connect(m_delete, &EditorPillButton::clicked, this, [this] { emit deleteRequested(m_list->chosen()); });
    hide();
}

void EditorPagesPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_list->applyEditorTheme(dark);
    m_seg->applyEditorTheme(dark);
    m_edit->applySearchTheme(dark);
    m_number->setStyleSheet(QStringLiteral("QLineEdit { background: %1; color: %2; border: none; border-radius: 20px;"
                                           " padding: 0 40px; selection-background-color: rgba(10,132,255,0.24); selection-color: %2; }")
                                .arg(m_pal.fill1.name(QColor::HexArgb), m_pal.text.name()));
    for (EditorIconButton* button : {m_expandBtn, m_trash, m_add, m_back, m_less, m_more})
        button->applyEditorTheme(dark);
    for (EditorPillButton* button : {m_addBtn, m_cancel, m_delete})
        button->applyEditorTheme(dark);
}

void EditorPagesPopover::load(Source source, int maxHeight, bool keep) {
    m_count = source.count;
    m_canExpand = source.canExpand;
    m_canAdd = source.canAdd;
    if (m_strip) {
        loadStrip(std::move(source), maxHeight, keep);
        return;
    }
    const bool button = m_canExpand || source.canChangeDocument;
    m_expandBtn->setIcon(m_canExpand ? QStringLiteral("expand") : QStringLiteral("docs"));
    m_expandBtn->setToolTip(m_canExpand ? tr("Ver en grande") : tr("Ver otro documento"));
    constexpr int w = 344 - 20, x = 10;
    m_list->resize(w, m_list->height());
    m_list->load(std::move(source));
    const int most = std::min({400, (parentWidget() ? parentWidget()->height() : 900) / 2, maxHeight - 116});
    const int listH = std::max(132, std::min(most, int(std::ceil(m_list->pagesHeight())))); // con pocas hojas, ni un hueco de más
    setFixedSize(w + 2 * x, listH + 116);
    m_seg->setGeometry(x, x, button ? w - 48 : w, 40);
    m_expandBtn->setVisible(button);
    m_expandBtn->move(x + w - 40, x);
    m_list->setGeometry(x, x + 46, w, listH);

    const int y = height() - x - 40;
    m_edit->setGeometry(x, y, m_canAdd ? w - (m_count > 1 ? 96 : 48) : w, 40);
    m_trash->move(x + w - 88, y);
    m_add->move(x + w - 40, y);
    m_back->move(x, y);
    m_number->setGeometry(x + 48, y, 148, 40);
    m_less->move(m_number->x(), y);
    m_more->move(m_number->x() + 108, y);
    m_addBtn->setGeometry(x + 204, y, w - 204, 40);
    m_cancel->setGeometry(x, y, 112, 40);
    m_edit->clear();
    showFoot(Foot::Go);
    m_list->showIndex(m_seg->currentIndex() == 1, keep);
}

// Tableta: una tira delgada a la derecha, de arriba abajo. Cada toque en + agrega una hoja.
void EditorPagesPopover::loadStrip(Source source, int height, bool keep) {
    constexpr int w = 148, x = 8, foot = 52;
    setFixedSize(w, height);
    m_seg->hide();
    m_expandBtn->hide();
    m_list->setGeometry(x, 4, w - 2 * x, height - foot - 4);
    m_list->load(std::move(source));
    m_trash->move(w / 2 - 50, height - foot + 6);
    m_add->move(w / 2 + 10, height - foot + 6);
    m_delete->setFixedWidth(w - 2 * x);
    showFoot(Foot::Go);
    m_list->showIndex(false, keep);
}

void EditorPagesPopover::choosePages(int first) {
    if (m_seg->currentIndex() != 0) { // se elige sobre las miniaturas
        m_seg->setCurrentIndex(0);
        m_list->showIndex(false);
    }
    showFoot(Foot::Delete);
    m_list->setChoosing(true, first);
    showChosen();
}

void EditorPagesPopover::showFoot(Foot foot) {
    const bool go = foot == Foot::Go, add = foot == Foot::Add, remove = foot == Foot::Delete;
    m_list->setChoosing(false);
    m_edit->setVisible(go && !m_strip);
    if (m_strip) {
        const int list = height() - (remove ? 104 : 52) - 4;
        m_list->setFixedHeight(list);
        m_cancel->setGeometry(8, height() - 46, width() - 16, 40);
    }
    m_trash->setVisible(go && m_canAdd && m_count > 1); // la única página no se elimina
    m_add->setVisible(go && m_canAdd);
    for (QWidget* w : {static_cast<QWidget*>(m_back), static_cast<QWidget*>(m_number), static_cast<QWidget*>(m_less),
                       static_cast<QWidget*>(m_more), static_cast<QWidget*>(m_addBtn)})
        w->setVisible(add);
    m_cancel->setVisible(remove);
    m_delete->setVisible(remove);
    if (add) {
        m_number->setText(QStringLiteral("1"));
        m_less->raise();
        m_more->raise();
        if (!tabletUi()) // en la tableta taparía todo con el teclado: sale al tocar el número
            m_number->setFocus();
        m_number->selectAll(); // escribir otro número lo cambia
    }
}

void EditorPagesPopover::stepCount(int by) {
    m_number->setText(QString::number(std::clamp(m_number->text().toInt() + by, 1, 100)));
}

void EditorPagesPopover::showCount() {
    m_addBtn->setActive(m_number->hasAcceptableInput());
}

void EditorPagesPopover::showChosen() {
    const int n = int(m_list->chosen().size());
    m_delete->setActive(n > 0 && n < m_count);
    m_delete->setText(n == 0 ? tr("Elige páginas") : n >= m_count ? tr("Deja al menos una")
                      : n == 1 ? tr("Eliminar página") : tr("Eliminar %1 páginas").arg(n));
    if (m_strip) {
        m_delete->setText(n == 0 || n >= m_count ? tr("Eliminar") : tr("Eliminar %1").arg(n));
        m_delete->setGeometry(8, height() - 92, width() - 16, 40);
        return;
    }
    m_delete->setGeometry(m_cancel->geometry().right() + 9, m_cancel->y(), width() - m_cancel->geometry().right() - 19, 40);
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
