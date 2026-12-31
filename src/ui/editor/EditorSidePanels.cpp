#include "ui/editor/EditorSidePanels.h"
#include "ui/FileDialogs.h"

#include "core/UsageRank.h"
#include "core/Utils.h"
#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorLibraryPage.h"
#include "ui/editor/ElementsThumbs.h"
#include "ui/home/HomeTheme.h"
#include "engine/SealLibrary.h"
#include "engine/StoreCatalog.h"

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QTemporaryDir>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace finily {

// ---------------- EditorElementsPanel ----------------

struct ElementItem {
    enum Kind { Header, Tool, Sticker, Photo, Seal, Button, Note, Pack };
    Kind kind = Header;
    QRectF rect;
    QString id;    // ruta, texto del sello, paquete de la Tienda o acción
    QString text;
    QString sub;
    QString actionLabel; // vacío = «Quitar» / «Agregar»
    QColor color;
    bool own = false;      // suyo: se puede quitar
    bool favorite = false;
    bool on = false;       // paquete agregado
    QStringList thumbs = {}; // lo que enseña el paquete
};

namespace {
constexpr int kElW = 372;
constexpr qreal kElLeft = 14.0;
constexpr qreal kElInner = kElW - 2.0 * kElLeft;
constexpr int kTabsTop = 8, kTabH = 54, kSearchTop = 70, kSearchH = 42, kBodyTop = 120, kFootH = 62;
const QString kSecRecent = QStringLiteral("/recientes");
const QString kSecFavorite = QStringLiteral("/favoritos");
const QString kOnlyGif = QStringLiteral("/gif");
const QString kMySealsKey = QStringLiteral("elements/mySeals"); // «#color|texto»
const QString kLooseImagesKey = QStringLiteral("editor/recentImages");
const QString kNewPack = QStringLiteral("new"), kLooseImage = QStringLiteral("image"); // botones

void paintFitted(QPainter& p, const QRectF& box, const QPixmap& pm) {
    if (pm.isNull())
        return;
    const QSizeF sc = QSizeF(pm.size()).scaled(box.size(), Qt::KeepAspectRatio);
    p.drawPixmap(QRectF(box.center() - QPointF(sc.width() * 0.5, sc.height() * 0.5), sc), pm, QRectF(pm.rect()));
}
} // namespace

// Lista de Elementos.
class ElementsView : public EditorScrollView {
public:
    ElementsView(ElementsThumbs* thumbs, QWidget* parent) : EditorScrollView(parent), m_thumbs(thumbs) {
        setProperty("longPressMenu", true);
    }

    std::function<void(const ElementItem&)> onTap;
    std::function<void(const ElementItem&, const QRect&)> onMenu;
    std::function<QString(const ElementItem&)> thumbKey;
    std::function<bool(const QString& path)> isAnimated;

    void setItems(QVector<ElementItem> items, qreal height) {
        m_items = std::move(items);
        setContentHeight(height);
    }

protected:
    void paintContent(QPainter& p, const QRectF& visible) override {
        for (int i = 0; i < m_items.size(); ++i) {
            const ElementItem& it = m_items.at(i);
            if (!it.rect.intersects(visible))
                continue;
            const QRectF r = it.rect;
            const bool hov = i == m_hover;
            switch (it.kind) {
            case ElementItem::Header: {
                p.setFont(editorFont(13.0, QFont::DemiBold));
                p.setPen(m_pal.text2);
                const QString t = p.fontMetrics().elidedText(it.text, Qt::ElideRight, int(r.width() - 100.0));
                p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, t);
                if (!it.sub.isEmpty()) {
                    const qreal x = QFontMetricsF(p.font()).horizontalAdvance(t) + 7.0;
                    p.setFont(editorFont(13.0, QFont::Medium));
                    p.drawText(r.adjusted(x, 0.0, 0.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, it.sub);
                }
                break;
            }
            case ElementItem::Tool:
                if (hov) {
                    p.setPen(Qt::NoPen);
                    p.setBrush(m_pal.hover);
                    p.drawEllipse(r);
                }
                paintUiIcon(&p, r.adjusted(8.0, 8.0, -8.0, -8.0), it.text, hov ? m_pal.text : m_pal.text2);
                break;
            case ElementItem::Photo:
                fillRound(p, r, 14.0, m_pal.card);
                if (hov)
                    fillRound(p, r, 14.0, m_pal.hover);
                if (const QPixmap* pm = m_thumbs->get(thumbKey(it)))
                    paintFitted(p, r.adjusted(7.0, 7.0, -7.0, -7.0), *pm);
                break;
            case ElementItem::Sticker: {
                if (hov)
                    fillRound(p, r, 14.0, m_pal.hover);
                const QRectF box = r.adjusted(8.0, 8.0, -8.0, -8.0);
                const QPixmap* pm = m_thumbs->get(thumbKey(it));
                if (!pm) {
                    fillRound(p, box, 9.0, m_pal.fill1);
                    break;
                }
                paintFitted(p, box, *pm);
                if (it.favorite)
                    paintUiIcon(&p, QRectF(r.left() + 5.0, r.top() + 5.0, 12.0, 12.0), QStringLiteral("star"),
                                QColor("#FACC15"));
                if (isAnimated(it.id)) {
                    const QRectF badge(box.right() - 28.0, box.bottom() - 16.0, 26.0, 14.0);
                    fillRound(p, badge, 7.0, QColor(20, 20, 24, 190));
                    p.setFont(editorFont(9.0, QFont::Bold));
                    p.setPen(Qt::white);
                    p.drawText(badge, Qt::AlignCenter, QStringLiteral("GIF"));
                }
                break;
            }
            case ElementItem::Seal: {
                if (hov)
                    fillRound(p, r, 12.0, m_pal.hover);
                if (const QPixmap* pm = m_thumbs->get(thumbKey(it)))
                    paintFitted(p, r.adjusted(5.0, 5.0, -5.0, -5.0), *pm);
                break;
            }
            case ElementItem::Pack: {
                fillRound(p, r, 16.0, m_pal.card);
                const qreal side = r.height() - 24.0;
                qreal x = r.left() + 12.0;
                if (!it.text.isEmpty()) {
                    p.setFont(courseBadgeFont());
                    p.setPen(m_dark ? it.color.lighter(150) : it.color);
                    p.drawText(QRectF(x, r.top(), side, r.height()), Qt::AlignCenter, it.text);
                }
                for (const QString& key : it.thumbs) {
                    const qreal w = key.startsWith(QLatin1Char('z')) ? side * 2.0 : side;
                    if (const QPixmap* pm = m_thumbs->get(key))
                        paintFitted(p, QRectF(x, r.top() + 12.0, w, side), *pm);
                    x += w + 2.0;
                }
                x = std::max(x, r.left() + 12.0 + side) + 12.0;
                const QRectF pill(r.right() - 98.0, r.center().y() - 17.0, 86.0, 34.0);
                const qreal w = pill.left() - x - 8.0;
                p.setFont(editorFont(15.0, QFont::DemiBold));
                p.setPen(m_pal.text);
                p.drawText(QRectF(x, r.center().y() - 20.0, w, 20.0), Qt::AlignLeft | Qt::AlignVCenter,
                           p.fontMetrics().elidedText(it.sub.section(QLatin1Char('\n'), 0, 0), Qt::ElideRight, int(w)));
                p.setFont(editorFont(13.0, QFont::Normal));
                p.setPen(m_pal.text2);
                p.drawText(QRectF(x, r.center().y() + 1.0, w, 18.0), Qt::AlignLeft | Qt::AlignVCenter, it.sub.section(QLatin1Char('\n'), 1));
                fillRound(p, pill, 17.0, it.on ? (hov ? m_pal.fill2 : m_pal.fill1) : (hov ? m_pal.accent.lighter(112) : m_pal.accent));
                p.setFont(editorFont(14.0, QFont::DemiBold));
                p.setPen(it.on ? m_pal.text : m_pal.accentFg);
                const QString pillText = it.actionLabel.isEmpty()
                    ? (it.on ? QStringLiteral("Quitar") : QStringLiteral("Agregar"))
                    : it.actionLabel;
                p.drawText(pill, Qt::AlignCenter, pillText);
                break;
            }
            case ElementItem::Button:
                fillRound(p, r, 16.0, hov ? m_pal.fill2 : m_pal.fill1);
                p.setFont(editorFont(15.0, QFont::DemiBold));
                p.setPen(m_pal.accentText);
                p.drawText(r.adjusted(12.0, 0.0, -12.0, 0.0), Qt::AlignCenter,
                           p.fontMetrics().elidedText(it.text, Qt::ElideRight, int(r.width() - 24.0)));
                break;
            case ElementItem::Note:
                p.setFont(editorFont(15.0, QFont::Normal));
                p.setPen(m_pal.text2);
                p.drawText(r, Qt::AlignCenter | Qt::TextWordWrap, it.text);
                break;
            }
        }
    }
    int itemAt(const QPointF& pos) const override {
        for (int i = 0; i < m_items.size(); ++i) {
            const ElementItem& it = m_items.at(i);
            if (it.kind != ElementItem::Header && it.kind != ElementItem::Note && it.rect.contains(pos))
                return i;
        }
        return -1;
    }
    void itemTapped(int i) override { onTap(ElementItem(m_items.at(i))); }
    void itemMenu(int i) override {
        const ElementItem it = m_items.at(i);
        onMenu(it, it.rect.translated(x(), y() - offset()).toRect());
    }

private:
    static void fillRound(QPainter& p, const QRectF& r, qreal radius, const QColor& c) {
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawRoundedRect(r, radius, radius);
    }

    ElementsThumbs* m_thumbs;
    QVector<ElementItem> m_items;
};

// Los paquetes de stickers, en una fila que se desplaza de lado.
class ElementsStrip : public QWidget {
public:
    struct Entry {
        QString key;
        QString label;
        QString icon;  // icono propio
        QString thumb; // o miniatura
        bool pinned = false; // siempre a la derecha (solo GIF, importar)
        bool on = false;     // interruptor encendido (solo GIF)
    };

    ElementsStrip(ElementsThumbs* thumbs, QWidget* parent)
        : QWidget(parent), m_thumbs(thumbs) {
        setMouseTracking(true);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
    }

    std::function<void(const QString& key)> onTap;

    void setEntries(const QVector<Entry>& entries, const QString& active) {
        m_entries = entries;
        m_active = active;
        place();
    }
    QString active() const { return m_active; }
    void setActive(const QString& key) {
        m_active = key;
        for (int i = 0; i < m_entries.size(); ++i) {
            if (m_entries.at(i).key != key || m_entries.at(i).pinned)
                continue;
            const QRectF r = m_rects.at(i);
            m_offset = std::clamp(std::clamp(m_offset, r.right() + 40.0 - viewW(), r.left() - 40.0), 0.0, maxOffset());
        }
        update();
    }
    void applyEditorTheme(bool dark) {
        m_dark = dark;
        m_pal = editorPaletteFor(dark);
        update();
    }

protected:
    void resizeEvent(QResizeEvent*) override { place(); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        for (int i = 0; i < m_entries.size(); ++i) {
            const Entry& e = m_entries.at(i);
            const QRectF r = rectOf(i);
            if (!r.intersects(QRectF(rect())))
                continue;
            p.save();
            if (!e.pinned)
                p.setClipRect(QRectF(0.0, 0.0, viewW(), height()));
            const bool on = e.on || e.key == m_active;
            p.setPen(Qt::NoPen);
            if (on || i == m_hover) {
                p.setBrush(on ? m_pal.fill2 : m_pal.hover);
                p.drawEllipse(r);
            }
            if (!e.icon.isEmpty())
                paintUiIcon(&p, r.adjusted(9.0, 9.0, -9.0, -9.0), e.icon, on ? m_pal.text : m_pal.text2);
            else if (const QPixmap* pm = e.thumb.isEmpty() ? nullptr : m_thumbs->get(e.thumb))
                paintFitted(p, r.adjusted(3.0, 3.0, -3.0, -3.0), *pm);
            else if (e.thumb.isEmpty()) {
                p.setFont(editorFont(13.0, QFont::Bold));
                p.setPen(on ? m_pal.text : m_pal.text2);
                p.drawText(r, Qt::AlignCenter, e.label);
            }
            p.restore();
        }
    }
    void mousePressEvent(QMouseEvent* e) override {
        m_pressX = e->position().x();
        m_pressOffset = m_offset;
        m_dragging = false;
        e->accept();
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        const qreal x = e->position().x();
        if (e->buttons() & Qt::LeftButton) {
            if (!m_dragging && std::abs(x - m_pressX) > 8.0 && maxOffset() > 0.0)
                m_dragging = true;
            if (m_dragging)
                scrollBy(m_pressOffset + m_pressX - x - m_offset);
            return;
        }
        const int h = indexAt(e->position());
        if (h != m_hover) {
            m_hover = h;
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        const int i = indexAt(e->position());
        if (e->button() == Qt::LeftButton && !m_dragging && i >= 0)
            onTap(QString(m_entries.at(i).key));
        m_dragging = false;
    }
    void wheelEvent(QWheelEvent* e) override {
        const QPointF d = wheelScroll(*e);
        scrollBy(-(std::abs(d.x()) > std::abs(d.y()) ? d.x() : d.y()));
        e->accept();
    }
    void leaveEvent(QEvent*) override {
        m_hover = -1;
        update();
    }
    void tabletEvent(QTabletEvent* e) override { e->ignore(); }

private:
    void place() {
        m_rects.clear();
        qreal x = kElLeft - 4.0;
        int pinnedLeft = pinnedCount();
        for (const Entry& e : std::as_const(m_entries)) {
            if (e.pinned) {
                m_rects.append(QRectF(width() - kElLeft + 3.0 - (kDot + 3.0) * pinnedLeft--, 0.0, kDot, kDot));
                continue;
            }
            m_rects.append(QRectF(x, 0.0, kDot, kDot));
            x += kDot + 3.0;
        }
        m_contentW = x + 6.0;
        m_offset = std::clamp(m_offset, 0.0, maxOffset());
        setActive(QString(m_active));
    }
    int pinnedCount() const {
        return int(std::count_if(m_entries.cbegin(), m_entries.cend(), [](const Entry& e) { return e.pinned; }));
    }
    qreal viewW() const { return width() - (pinnedCount() ? 8.0 + (kDot + 3.0) * pinnedCount() : 0.0); }
    qreal maxOffset() const { return std::max(0.0, m_contentW - viewW()); }
    QRectF rectOf(int i) const {
        return m_entries.at(i).pinned ? m_rects.at(i) : m_rects.at(i).translated(-m_offset, 0.0);
    }
    int indexAt(const QPointF& pos) const {
        for (int i = int(m_entries.size()) - 1; i >= 0; --i)
            if (rectOf(i).contains(pos) && (m_entries.at(i).pinned || pos.x() < viewW()))
                return i;
        return -1;
    }
    void scrollBy(qreal dx) {
        m_offset = std::clamp(m_offset + dx, 0.0, maxOffset());
        update();
    }

    static constexpr qreal kDot = 38.0;
    ElementsThumbs* m_thumbs;
    QVector<Entry> m_entries;
    QVector<QRectF> m_rects;
    QString m_active;
    qreal m_contentW = 0.0;
    qreal m_offset = 0.0;
    qreal m_pressX = 0.0;
    qreal m_pressOffset = 0.0;
    bool m_dragging = false;
    int m_hover = -1;
    bool m_dark = false;
    EditorPalette m_pal = editorPaletteFor(false);
};

EditorElementsPanel::EditorElementsPanel(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas),
      m_thumbs(std::make_unique<ElementsThumbs>()) {
    setGrouped(true);
    setCornerRadius(tokens::radius::Window);
    setMouseTracking(true);
    hide();

    m_tab = Tab(std::clamp(readAppSetting(QStringLiteral("elements/lastTab"), 0).toInt(), 0, kTabCount - 1));

    m_search = new EditorSearchField(QStringLiteral("Buscar en todo"), this);
    m_search->setLook(14.0, 20.0, kSearchH / 2);
    m_search->setFont(editorFont(15.0, QFont::Medium));
    connect(m_search, &EditorSearchField::escapePressed, this, &EditorElementsPanel::closeRequested);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString& text) {
        m_library->setQuery(text);
        relayout();
    });

    m_library = new EditorLibraryPage(canvas, parent ? parent->parentWidget() : nullptr, this);
    connect(m_library, &EditorLibraryPage::writeRequested, this, &EditorElementsPanel::writeRequested);
    connect(m_library, &EditorLibraryPage::sealTapped, this, [this](const QString& text, const QColor& color) {
        place([&] { return m_canvas->insertSeal(text, color); });
    });
    connect(m_library, &EditorLibraryPage::photoTapped, this, [this](const QString& path) {
        for (const MediaPack& pack : std::as_const(m_stickers))
            if (pack.files.contains(path))
                return useSticker(path);
        place([&] { return m_canvas->importImageFile(path); });
    });
    m_library->setOwnImages([this](const QString& query) { return findImages(query); });

    m_view = new ElementsView(m_thumbs.get(), this);
    m_view->thumbKey = [this](const ElementItem& it) {
        return it.kind == ElementItem::Seal ? sealThumbKey(it.text, it.color)
                                            : QString(QLatin1Char(it.kind == ElementItem::Photo ? 'p' : 's') + it.id);
    };
    m_view->isAnimated = [this](const QString& path) { return isAnimated(path); };
    m_view->onTap = [this](const ElementItem& it) { useItem(it); };
    m_view->onMenu = [this](const ElementItem& it, const QRect& r) { openItemMenu(it, r); };
    connect(m_view, &EditorScrollView::scrolled, this, &EditorElementsPanel::syncDockWithScroll);

    m_newSeal = new EditorSearchField(QStringLiteral("Escribe uno tuyo…"), this);
    m_newSeal->setLook(16.0, 0.0, kSearchH / 2);
    m_newSeal->setFont(editorFont(15.0, QFont::Medium));
    m_newSeal->setMaxLength(24);
    connect(m_newSeal, &EditorSearchField::escapePressed, this, &EditorElementsPanel::closeRequested);
    connect(m_newSeal, &QLineEdit::returnPressed, this, &EditorElementsPanel::createSeal);
    m_newSealBtn = new EditorIconButton(QStringLiteral("plus"), QStringLiteral("ui"), this);
    m_newSealBtn->setFixedSize(kSearchH, kSearchH);
    connect(m_newSealBtn, &EditorIconButton::clicked, this, &EditorElementsPanel::createSeal);

    m_dock = new ElementsStrip(m_thumbs.get(), this);
    m_dock->onTap = [this](const QString& key) {
        if (key == QLatin1String("+"))
            emit packRequested(PackKind::Stickers, {});
        else if (key == kOnlyGif) {
            m_onlyGif = !m_onlyGif;
            m_view->scrollTo(0.0, false);
            rebuild();
            rebuildStrips();
        } else
            jumpTo(key);
    };
    m_thumbs->make = [this](const QString& key) { return makeThumb(key); };
    m_thumbs->ready = [this] {
        m_view->update();
        m_dock->update();
    };

    m_menuAnchor = new QWidget(this);
    m_menuAnchor->hide();

    auto& store = StoreCatalog::instance();
    const auto refreshIfStore = [this] {
        if (m_store)
            rebuild();
    };
    connect(&store, &StoreCatalog::catalogLoadingChanged, this, refreshIfStore);
    connect(&store, &StoreCatalog::catalogUpdated, this, refreshIfStore);
    connect(&store, &StoreCatalog::catalogError, this, refreshIfStore);
    connect(&store, &StoreCatalog::packDownloadProgress, this, [this](const QString&, int) {
        if (m_store)
            rebuild();
    });
    connect(&store, &StoreCatalog::packInstalled, this, [this](const QString& packId) {
        if (const auto info = StoreCatalog::instance().findPack(packId);
            info && info->kind == StorePackKind::Drawings && !info->courseId.isEmpty()) {
            setLibraryPackOn(QStringLiteral("for:") + info->courseId, true);
        }
        m_library->refresh();
        if (m_store)
            rebuild();
    });
    connect(&store, &StoreCatalog::packRemoved, this, [this](const QString&) {
        m_library->refresh();
        if (m_store)
            rebuild();
    });
    connect(&store, &StoreCatalog::packError, this, [this](const QString&, const QString&) {
        if (m_store)
            rebuild();
    });
}

EditorElementsPanel::~EditorElementsPanel() = default;

void EditorElementsPanel::setDropdownOpener(DropdownRequestFn fn) {
    m_dropdownOpener = std::move(fn);
}

void EditorElementsPanel::setDropPoint(std::function<QPointF(int nth)> fn) {
    m_dropPoint = fn;
    m_library->setDropPoint(std::move(fn));
}

void EditorElementsPanel::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_search->applySearchTheme(dark);
    m_newSeal->applySearchTheme(dark);
    m_newSealBtn->applyEditorTheme(dark);
    m_dock->applyEditorTheme(dark);
    m_view->applyEditorTheme(dark);
    m_library->applyEditorTheme(dark);
    m_library->refresh();
}

void EditorElementsPanel::openTab(int tab) {
    if (tab >= 0 && tab < kTabCount) {
        m_tab = Tab(tab);
        writeAppSetting(QStringLiteral("elements/lastTab"), tab);
    }
    m_dropped = 0;
    m_store = false;
    {
        const QSignalBlocker blocker(m_search);
        m_search->clear();
    }
    m_library->prepareToOpen();
    m_view->scrollTo(0.0, false);
    syncFromCanvas();
    relayout();
}

bool EditorElementsPanel::goBack() {
    if (!m_search->text().isEmpty())
        m_search->clear();
    else if (m_store)
        setStore(false);
    else if (m_tab == Formulas && !m_library->activeCourseId().isEmpty())
        m_library->showCoursesRoot();
    else
        return false;
    return true;
}

void EditorElementsPanel::setStore(bool on) {
    m_store = on;
    if (on)
        StoreCatalog::instance().refreshCatalog();
    {
        const QSignalBlocker blocker(m_search);
        m_search->clear();
    }
    m_library->setQuery({});
    m_library->refresh();
    m_view->scrollTo(0.0, false);
    rebuild();
    rebuildStrips();
    relayout();
}

void EditorElementsPanel::syncFromCanvas() {
    loadPacks();
    m_library->refresh();
    rebuild();
    rebuildStrips();
}

void EditorElementsPanel::search(const QString& text) {
    m_search->setText(text);
}

void EditorElementsPanel::focusSearch() {
    m_search->setFocus();
    m_search->selectAll();
}

void EditorElementsPanel::resizeEvent(QResizeEvent* event) {
    EditorGlassCard::resizeEvent(event);
    relayout();
}

void EditorElementsPanel::relayout() {
    const int side = int(kElLeft), inner = width() - 2 * side, foot = height() - kFootH;
    const bool searching = !m_search->text().trimmed().isEmpty();
    const bool lists = !searching && (m_store || m_tab != Formulas);
    const bool stickers = lists && !m_store && m_tab == Stickers, seals = lists && !m_store && m_tab == Seals;
    int top = kBodyTop;
    m_search->setVisible(!m_store);
    m_search->setGeometry(side, kSearchTop, inner, kSearchH);
    if (m_store)
        top = kSearchTop + 44;
    m_dock->setVisible(stickers);
    m_dock->setGeometry(0, top, width(), 40);
    m_newSeal->setVisible(seals);
    m_newSeal->setGeometry(side, top, inner - kSearchH - 8, kSearchH);
    m_newSealBtn->setVisible(seals);
    m_newSealBtn->move(side + inner - kSearchH, top);
    top += stickers ? 46 : seals ? 52 : 0;
    m_view->setVisible(lists);
    m_view->setGeometry(1, top, width() - 2, std::max(1, foot - top));
    m_library->setVisible(!lists);
    m_library->setGeometry(1, kBodyTop, width() - 2, std::max(1, foot - kBodyTop));
    update();
}

QRectF EditorElementsPanel::hitRect(int hit) const {
    if (hit < kTabCount) {
        const qreal w = (width() - 2.0 * kTabsTop - 46.0) / kTabCount;
        return {kTabsTop + hit * w, kTabsTop, w, kTabH};
    }
    if (hit == kCloseHit)
        return {width() - 50.0, kTabsTop + (kTabH - 38.0) * 0.5, 38.0, 38.0};
    return {kElLeft, height() - kFootH + 10.0, width() - 2.0 * kElLeft, 40.0};
}

int EditorElementsPanel::hitAt(const QPointF& pos) const {
    for (int hit = 0; hit <= kStoreHit; ++hit)
        if (hitRect(hit).contains(pos))
            return hit;
    return -1;
}

void EditorElementsPanel::mouseMoveEvent(QMouseEvent* event) {
    const int hit = hitAt(event->position());
    if (hit == m_hover)
        return;
    m_hover = hit;
    setCursor(hit >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void EditorElementsPanel::leaveEvent(QEvent*) {
    m_hover = -1;
    update();
}

void EditorElementsPanel::mouseReleaseEvent(QMouseEvent* event) {
    const int hit = event->button() == Qt::LeftButton ? hitAt(event->position()) : -1;
    if (hit == kCloseHit) {
        emit closeRequested();
    } else if (hit == kStoreHit) {
        setStore(!m_store);
    } else if (hit >= 0) {
        const bool store = m_store; // en la Tienda, las pestañas cambian lo que se agrega
        openTab(hit);
        if (store)
            setStore(true);
    }
}

void EditorElementsPanel::hideEvent(QHideEvent* event) {
    if (m_thumbs)
        m_thumbs->clear();
    EditorGlassCard::hideEvent(event);
}

void EditorElementsPanel::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    static const QPair<const char*, const char*> kTabs[kTabCount] = {
        {"sigma", "Fórmulas"}, {"stickers", "Stickers"}, {"sello", "Sellos"}, {"img", "Imágenes"}};
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    for (int i = 0; i < kTabCount; ++i) {
        const QRectF r = hitRect(i);
        const bool on = i == m_tab;
        if (on || i == m_hover) {
            p.setPen(Qt::NoPen);
            p.setBrush(on ? m_pal.fill2 : m_pal.hover);
            p.drawRoundedRect(r, 16.0, 16.0);
        }
        const QColor ink = on ? m_pal.text : m_pal.text2;
        paintUiIcon(&p, QRectF(r.center().x() - 10.5, r.top() + 8.0, 21.0, 21.0), QLatin1String(kTabs[i].first), ink);
        p.setFont(editorFont(12.0, QFont::DemiBold));
        p.setPen(ink);
        p.drawText(QRectF(r.left(), r.top() + 31.0, r.width(), 16.0), Qt::AlignCenter, QString::fromUtf8(kTabs[i].second));
    }
    const QRectF close = hitRect(kCloseHit);
    if (m_hover == kCloseHit) {
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.hover);
        p.drawEllipse(close);
    }
    paintUiIcon(&p, close.adjusted(9.0, 9.0, -9.0, -9.0), QStringLiteral("x"), m_pal.text2);

    if (m_store) {
        p.setFont(editorFont(20.0, QFont::DemiBold));
        p.setPen(m_pal.text);
        p.drawText(QRectF(kElLeft + 6.0, kSearchTop, width() - 2.0 * kElLeft, 34.0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Tienda"));
    }

    const QRectF foot = hitRect(kStoreHit);
    p.setPen(Qt::NoPen);
    p.setBrush(m_hover == kStoreHit ? m_pal.fill2 : m_pal.fill1);
    p.drawRoundedRect(foot, 20.0, 20.0);
    p.setFont(editorFont(15.0, QFont::DemiBold));
    const QString label = m_store ? QStringLiteral("Listo") : QStringLiteral("Tienda");
    const qreal textW = p.fontMetrics().horizontalAdvance(label), iconW = m_store ? 0.0 : 26.0;
    const qreal x = foot.center().x() - (textW + iconW) * 0.5;
    if (!m_store)
        paintUiIcon(&p, QRectF(x, foot.center().y() - 9.0, 18.0, 18.0), QStringLiteral("download"), m_pal.accentText);
    p.setPen(m_pal.accentText);
    p.drawText(QRectF(x + iconW, foot.top(), textW + 4.0, foot.height()), Qt::AlignLeft | Qt::AlignVCenter, label);
}

void EditorElementsPanel::loadPacks() {
    m_stickers = loadMediaPacks(PackKind::Stickers);
    m_images = loadMediaPacks(PackKind::Images);
    const auto existing = [](const QStringList& paths) {
        QStringList out;
        for (const QString& p : paths)
            if (!out.contains(p) && QFileInfo::exists(p))
                out.append(p);
        return out;
    };
    m_recents = existing(frequentItems(QStringLiteral("stickers/recents"), 12));
    m_favorites = existing(readAppSetting(QStringLiteral("stickers/favorites")).toStringList());
    m_loose = existing(readAppSetting(kLooseImagesKey).toStringList());
}

void EditorElementsPanel::showPack(PackKind kind, const QString& name) {
    if (kind == PackKind::Stickers)
        setLibraryPackOn(QStringLiteral("sti:") + name, true);
    m_onlyGif = false;
    m_thumbs->clear();
    openTab(kind == PackKind::Stickers ? Stickers : Images);
    jumpTo(name);
}

// Más imágenes a un paquete o sección que ya existe, sin pasar por su hoja.
void EditorElementsPanel::addToPack(PackKind kind, const QString& name) {
    const QStringList picked = askPackFiles(window(), kind);
    if (picked.isEmpty())
        return;
    const QTemporaryDir unpacked;
    for (const MediaPack& pack : loadMediaPacks(kind))
        if (pack.name == name)
            saveMediaPack(kind, name, name, pack.files + packImages(picked, unpacked));
    showPack(kind, name);
}

// Lo suyo que responde al buscador: por el nombre del paquete o de la sección, o por el de la imagen.
QVector<MediaPack> EditorElementsPanel::findImages(const QString& query) const {
    const QString key = editorSearchKey(query);
    QVector<MediaPack> found;
    for (const MediaPack& pack : m_stickers)
        if (libraryPackOn(QStringLiteral("sti:") + pack.name) && !pack.files.isEmpty() && editorSearchKey(pack.name).contains(key))
            found.append(pack);
    for (const MediaPack& pack : m_images) {
        MediaPack part = pack;
        if (!editorSearchKey(pack.name).contains(key))
            part.files.removeIf([&](const QString& f) { return !editorSearchKey(QFileInfo(f).completeBaseName()).contains(key); });
        if (!part.files.isEmpty())
            found.append(part);
    }
    return found;
}

void EditorElementsPanel::toggleFavoriteSticker(const QString& path) {
    if (!m_favorites.removeOne(path))
        m_favorites.prepend(path);
    writeAppSetting(QStringLiteral("stickers/favorites"), m_favorites);
}

void EditorElementsPanel::rebuild() {
    QVector<ElementItem> items;
    m_sections.clear();
    qreal y = 0.0;
    if (m_store)
        rebuildStore(items, y);
    else if (m_tab == Stickers)
        rebuildStickers(items, y);
    else if (m_tab == Seals)
        rebuildSeals(items, y);
    else if (m_tab == Images)
        rebuildImages(items, y);
    m_view->setItems(std::move(items), y + 14.0);
}

namespace {
ElementItem elementHeader(const QString& text, const QString& count, qreal& y) {
    ElementItem h;
    h.kind = ElementItem::Header;
    y += y > 0.0 ? 14.0 : 2.0;
    h.rect = QRectF(kElLeft + 8.0, y, kElInner - 16.0, 17.5);
    h.text = text;
    h.sub = count;
    y += 23.5;
    return h;
}

ElementItem elementNote(const QString& text, qreal& y) {
    ElementItem n;
    n.kind = ElementItem::Note;
    n.rect = QRectF(kElLeft + 20.0, y + 30.0, kElInner - 40.0, 60.0);
    n.text = text;
    y += 104.0;
    return n;
}

ElementItem elementButton(const QString& id, const QString& text, qreal& y) {
    ElementItem b;
    b.kind = ElementItem::Button;
    b.rect = QRectF(kElLeft, y, kElInner, 44.0);
    b.id = id;
    b.text = text;
    y += 44.0;
    return b;
}

// El título de algo suyo, con «+» para agregarle imágenes y el lápiz para editarlo.
void elementPackHeader(QVector<ElementItem>& items, const MediaPack& pack, int count, qreal& y) {
    items.append(elementHeader(pack.name, count > 0 ? QString::number(count) : QString(), y));
    const QRectF line = items.last().rect;
    for (const auto& [slot, action, icon] : {std::tuple(2, "add:", "plus"), std::tuple(1, "edit:", "pen")}) {
        ElementItem tool;
        tool.kind = ElementItem::Tool;
        tool.rect = QRectF(kElLeft + kElInner - slot * 34.0, line.center().y() - 16.0, 32.0, 32.0);
        tool.id = QLatin1String(action) + pack.name;
        tool.text = QLatin1String(icon);
        items.append(tool);
    }
    y += 4.0;
}

void elementGrid(QVector<ElementItem>& items, ElementItem::Kind kind, const QStringList& files, bool own,
                 const QSet<QString>& favorites, qreal& y) {
    const int columns = kind == ElementItem::Photo ? 3 : 4;
    const qreal gap = kind == ElementItem::Photo ? 8.0 : 4.0, cell = (kElInner - (columns - 1) * gap) / columns;
    for (int i = 0; i < files.size(); ++i) {
        ElementItem it;
        it.kind = kind;
        it.rect = QRectF(kElLeft + (i % columns) * (cell + gap), y + (i / columns) * (cell + gap), cell, cell);
        it.id = files.at(i);
        it.own = own;
        it.favorite = favorites.contains(it.id);
        items.append(it);
    }
    if (!files.isEmpty())
        y += (files.size() + columns - 1) / columns * (cell + gap) - gap;
}
} // namespace

void EditorElementsPanel::rebuildStickers(QVector<ElementItem>& items, qreal& y) {
    const QSet<QString> favs(m_favorites.cbegin(), m_favorites.cend());
    const auto shown = [this](QStringList files) {
        if (m_onlyGif)
            files.removeIf([this](const QString& f) { return !isAnimated(f); });
        return files;
    };
    const auto section = [&](const QString& key, const QString& title, const QStringList& files) {
        if (files.isEmpty())
            return;
        m_sections.append({key, y});
        items.append(elementHeader(title, {}, y));
        elementGrid(items, ElementItem::Sticker, files, false, favs, y);
    };
    section(kSecRecent, QStringLiteral("Frecuentes"), shown(m_recents));
    section(kSecFavorite, QStringLiteral("Favoritos"), shown(m_favorites));
    for (const MediaPack& pack : std::as_const(m_stickers)) {
        const QStringList files = shown(pack.files);
        if (!libraryPackOn(QStringLiteral("sti:") + pack.name) || (m_onlyGif && files.isEmpty()))
            continue;
        m_sections.append({pack.name, y});
        elementPackHeader(items, pack, int(files.size()), y);
        elementGrid(items, ElementItem::Sticker, files, true, favs, y);
    }
    if (items.isEmpty() && m_onlyGif) {
        items.append(elementNote(QStringLiteral("No hay stickers que se muevan."), y));
    } else if (items.isEmpty()) {
        items.append(elementNote(QStringLiteral("Aún no tienes stickers. Haz un paquete con tus imágenes."), y));
        items.append(elementButton(kNewPack, QStringLiteral("Nuevo paquete"), y));
    }
}

// Sus secciones, y arriba las imágenes sueltas que trajo hace poco.
void EditorElementsPanel::rebuildImages(QVector<ElementItem>& items, qreal& y) {
    ElementItem loose = elementButton(kLooseImage, QStringLiteral("Insertar imagen"), y);
    ElementItem section = loose;
    loose.rect.setWidth((kElInner - 8.0) * 0.5);
    section.rect.setLeft(loose.rect.right() + 8.0);
    section.id = kNewPack;
    section.text = QStringLiteral("Nueva sección");
    items << loose << section;
    if (!m_loose.isEmpty()) {
        items.append(elementHeader(QStringLiteral("Recientes"), {}, y));
        elementGrid(items, ElementItem::Photo, m_loose, false, {}, y);
    }
    for (const MediaPack& pack : std::as_const(m_images)) {
        m_sections.append({pack.name, y});
        elementPackHeader(items, pack, int(pack.files.size()), y);
        elementGrid(items, ElementItem::Photo, pack.files, true, {}, y);
    }
    if (m_loose.isEmpty() && m_images.isEmpty())
        items.append(elementNote(QStringLiteral("Haz una sección por curso o por tema y guarda ahí tus imágenes."), y));
}

void EditorElementsPanel::rebuildSeals(QVector<ElementItem>& items, qreal& y) {
    const QStringList saved = savedSeals();
    items.append(elementHeader(QStringLiteral("Mis sellos"), saved.isEmpty() ? QString() : QString::number(saved.size()), y));
    if (saved.isEmpty()) {
        ElementItem how = elementNote(QStringLiteral("Selecciona algo de tu hoja y en ⋯ elige «Guardar como sello»."), y);
        how.rect.translate(0.0, -24.0);
        y -= 40.0;
        items.append(how);
    }
    elementGrid(items, ElementItem::Photo, saved, true, {}, y);
    QVector<SealPreset> all;
    const int own = [&] {
        for (const QString& s : readAppSetting(kMySealsKey).toStringList())
            all.append({s.section(QLatin1Char('|'), 1), QColor(s.section(QLatin1Char('|'), 0, 0)), QStringLiteral("Míos")});
        return int(all.size());
    }();
    for (const SealPreset& s : sealPresets())
        if (libraryPackOn(QStringLiteral("sel:") + s.category))
            all.append(s);

    constexpr qreal kSealH = 45.0;
    QString category;
    qreal x = kElLeft;
    bool open = false;
    for (int i = 0; i < all.size(); ++i) {
        const SealPreset& s = all.at(i);
        if (s.category != category) {
            if (open)
                y += kSealH;
            category = s.category;
            items.append(elementHeader(category, {}, y));
            x = kElLeft;
            open = true;
        }
        const QSizeF art = sealThumbnailSize(s.text);
        const qreal w = std::min(kElInner, art.width() * (kSealH - 10.0) / std::max(1.0, art.height()) + 10.0);
        if (x > kElLeft && x + w > kElLeft + kElInner) {
            x = kElLeft;
            y += kSealH + 4.0;
        }
        ElementItem it;
        it.kind = ElementItem::Seal;
        it.rect = QRectF(x, y, w, kSealH);
        it.text = s.text;
        it.color = s.color;
        it.own = i < own;
        items.append(it);
        x += w + 4.0;
    }
    if (open)
        y += kSealH;
}

// Lo que se puede agregar o quitar de la pestaña elegida.
void EditorElementsPanel::rebuildStore(QVector<ElementItem>& items, qreal& y) {
    const auto add = [&](const char* kind, const QString& id, const QString& name, const QString& count) -> ElementItem& {
        ElementItem it;
        it.kind = ElementItem::Pack;
        it.rect = QRectF(kElLeft, y, kElInner, 68.0);
        it.id = QLatin1String(kind) + id;
        it.sub = name + QLatin1Char('\n') + count;
        it.on = libraryPackOn(it.id);
        items.append(it);
        y += 76.0;
        return items.last();
    };
    auto& store = StoreCatalog::instance();
    const auto addRemoteDrawings = [&] {
        QVector<StorePackInfo> drawingPacks;
        for (const StorePackInfo& p : store.packs())
            if (p.kind == StorePackKind::Drawings)
                drawingPacks.append(p);
        if (drawingPacks.isEmpty()) {
            if (store.isLoading()) {
                items.append(elementNote(QStringLiteral("Cargando paquetes de GitHub…"), y));
            } else {
                const QString msg = store.lastError().isEmpty()
                    ? QStringLiteral("No hay paquetes de dibujos disponibles por ahora.")
                    : store.lastError();
                items.append(elementNote(msg, y));
                items.append(elementButton(QStringLiteral("store:retry"), QStringLiteral("Reintentar"), y));
            }
            return;
        }
        for (const StorePackInfo& pack : std::as_const(drawingPacks)) {
            const bool installed = store.isInstalled(pack.id);
            const bool downloading = store.isDownloading(pack.id);
            const int pct = store.downloadProgress(pack.id);
            ElementItem it;
            it.kind = ElementItem::Pack;
            it.rect = QRectF(kElLeft, y, kElInner, 68.0);
            it.id = QStringLiteral("store:") + pack.id;
            const QString statusLine = downloading
                ? QStringLiteral("Descargando %1%…").arg(std::max(0, pct))
                : installed ? QStringLiteral("Instalado · %1").arg(pack.subtitle)
                            : QStringLiteral("%1 · %2").arg(pack.subtitle, formatStoreSize(pack.sizeBytes));
            it.sub = pack.name + QLatin1Char('\n') + statusLine;
            it.on = installed;
            it.actionLabel = downloading ? QStringLiteral("%1%").arg(std::max(0, pct))
                           : installed ? QStringLiteral("Quitar")
                                       : QStringLiteral("Descargar");
            if (pack.courseId == QLatin1String("geometria")) {
                it.text = QStringLiteral("△");
                it.color = QColor("#16A34A");
            } else if (pack.courseId == QLatin1String("biologia")) {
                it.text = QStringLiteral("ADN");
                it.color = QColor("#15803D");
            } else if (pack.courseId == QLatin1String("quimica")) {
                it.text = QStringLiteral("H₂O");
                it.color = QColor("#9333EA");
            } else {
                it.text = QStringLiteral("↓");
                it.color = m_pal.accent;
            }
            items.append(it);
            y += 76.0;
        }
    };
    if (m_tab == Formulas) {
        for (const FormulaCourse& course : allFormulaCourses()) {
            ElementItem& it = add("for:", course.id, course.name, QStringLiteral("%1 fórmulas").arg(formulaCountForCourse(course.id)));
            it.text = course.badge;
            it.color = course.color;
        }
        items.append(elementHeader(QStringLiteral("Descargables (GitHub)"), {}, y));
        addRemoteDrawings();
    } else if (m_tab == Stickers) {
        items.append(elementButton(kNewPack, QStringLiteral("Nuevo paquete"), y));
        y += 10.0;
        for (const MediaPack& pack : std::as_const(m_stickers)) {
            ElementItem& it = add("sti:", pack.name, pack.name, QStringLiteral("%1 stickers").arg(pack.files.size()));
            for (const QString& file : pack.files.mid(0, 2))
                it.thumbs.append(QLatin1Char('s') + file);
        }
    } else if (m_tab == Seals) {
        const QVector<SealPreset> seals = sealPresets();
        for (int i = 0; i < seals.size();) {
            const SealPreset& first = seals.at(i);
            int n = 0;
            while (i < seals.size() && seals.at(i).category == first.category)
                ++i, ++n;
            add("sel:", first.category, first.category, QStringLiteral("%1 sellos").arg(n)).thumbs = {sealThumbKey(first.text, first.color)};
        }
    } else {
        addRemoteDrawings();
    }
}

QString EditorElementsPanel::sealThumbKey(const QString& text, const QColor& color) const {
    return QStringLiteral("z%1%2%3").arg(QLatin1Char(m_dark ? 'd' : 'l')).arg(color.name(), text);
}

void EditorElementsPanel::rebuildStrips() {
    if (m_tab != Stickers || m_store)
        return;
    QVector<ElementsStrip::Entry> entries;
    if (!m_recents.isEmpty())
        entries.append({kSecRecent, {}, QStringLiteral("clock"), {}});
    if (!m_favorites.isEmpty())
        entries.append({kSecFavorite, {}, QStringLiteral("star"), {}});
    for (const MediaPack& pack : std::as_const(m_stickers))
        if (libraryPackOn(QStringLiteral("sti:") + pack.name))
            entries.append({pack.name, pack.name.left(2), {}, pack.files.isEmpty() ? QString() : QLatin1Char('s') + pack.files.first()});
    if (!m_stickers.isEmpty())
        entries.append({kOnlyGif, QStringLiteral("GIF"), {}, {}, true, m_onlyGif});
    entries.append({QStringLiteral("+"), {}, QStringLiteral("plus"), {}, true});
    m_dock->setEntries(entries, m_sections.isEmpty() ? QString() : m_sections.first().first);
    syncDockWithScroll(m_view->offset());
}

void EditorElementsPanel::jumpTo(const QString& section) {
    for (const auto& s : std::as_const(m_sections)) {
        if (s.first != section)
            continue;
        // Mientras viaja, la fila marca el destino y no los paquetes por los que pasa.
        m_dock->setActive(section);
        m_jumpTarget = std::min(s.second, std::max(0.0, m_view->contentHeight() - m_view->height()));
        m_view->scrollTo(m_jumpTarget, true);
        QTimer::singleShot(420, this, [this] { m_jumpTarget = -1.0; });
        return;
    }
}

void EditorElementsPanel::syncDockWithScroll(qreal offset) {
    if (m_tab != Stickers || m_store || m_jumpTarget >= 0.0 || m_sections.isEmpty())
        return;
    QString key = m_sections.first().first;
    for (const auto& s : std::as_const(m_sections))
        if (s.second <= offset + 40.0)
            key = s.first;
    m_dock->setActive(key);
}

// Queda guardado en «Míos», con el color de tinta que se está usando. Repetirlo no lo duplica.
void EditorElementsPanel::createSeal() {
    const QString text = m_newSeal->text().trimmed();
    const auto same = [&](const QString& t) { return editorSearchKey(t) == editorSearchKey(text); };
    QStringList mine = readAppSetting(kMySealsKey).toStringList();
    const auto presets = sealPresets();
    if (text.isEmpty()
        || std::any_of(mine.cbegin(), mine.cend(), [&](const QString& s) { return same(s.section(QLatin1Char('|'), 1)); })
        || std::any_of(presets.cbegin(), presets.cend(), [&](const SealPreset& s) {
               return same(s.text) && libraryPackOn(QStringLiteral("sel:") + s.category);
           }))
        return;
    const QColor ink = m_canvas ? m_canvas->inkColor() : QColor("#1f5fa6");
    mine.prepend(ink.name(QColor::HexRgb) + QLatin1Char('|') + text);
    writeAppSetting(kMySealsKey, mine);
    m_newSeal->clear();
    m_view->scrollTo(0.0, false);
    rebuild();
}

// El lienzo inserta en su centro: se corre un instante la vista para que ese centro sea el sitio libre.
bool EditorElementsPanel::place(const std::function<bool()>& insert) {
    if (!m_canvas)
        return false;
    const Viewport view = m_canvas->viewport();
    if (m_dropPoint) {
        const QPointF shift = QPointF(m_canvas->width() * 0.5, m_canvas->height() * 0.5) - m_dropPoint(m_dropped);
        Viewport moved = view;
        moved.x += shift.x();
        moved.y += shift.y();
        const QSignalBlocker blocker(m_canvas);
        m_canvas->setViewport(moved);
    }
    m_placing = true;
    const bool done = insert();
    m_placing = false;
    if (m_dropPoint)
        m_canvas->setViewport(view);
    m_dropped += done; // el panel sigue abierto para poner varios
    return done;
}

void EditorElementsPanel::useItem(const ElementItem& item) {
    const PackKind kind = m_tab == Stickers ? PackKind::Stickers : PackKind::Images;
    if (item.kind == ElementItem::Button) {
        if (item.id == QLatin1String("store:retry"))
            StoreCatalog::instance().refreshCatalog(true);
        else if (item.id == kLooseImage)
            emit imageRequested();
        else
            emit packRequested(kind, {});
    } else if (item.kind == ElementItem::Tool) {
        const QString name = item.id.section(QLatin1Char(':'), 1);
        if (item.id.startsWith(QLatin1String("add:")))
            return addToPack(kind, name);
        for (const MediaPack& pack : kind == PackKind::Stickers ? m_stickers : m_images)
            if (pack.name == name)
                return emit packRequested(kind, MediaPack(pack));
    } else if (item.kind == ElementItem::Pack) {
        if (item.id.startsWith(QLatin1String("store:"))) {
            const QString packId = item.id.mid(6);
            auto& store = StoreCatalog::instance();
            if (store.isDownloading(packId))
                return;
            if (store.isInstalled(packId))
                store.removePack(packId);
            else
                store.downloadPack(packId);
            rebuild();
            return;
        }
        setLibraryPackOn(item.id, !item.on);
        rebuild();
    } else if (item.kind == ElementItem::Seal) {
        place([&] { return m_canvas->insertSeal(item.text, item.color); });
    } else if (item.kind == ElementItem::Sticker) {
        useSticker(item.id);
    } else if (item.kind == ElementItem::Photo) {
        place([&] { return m_tab == Seals ? m_canvas->insertSavedSeal(item.id) : m_canvas->importImageFile(item.id); });
    }
}

void EditorElementsPanel::useSticker(const QString& path) {
    if (place([&] { return m_canvas->insertStickerFile(path); }))
        recordUse(QStringLiteral("stickers/recents"), path, 12);
}

void EditorElementsPanel::openItemMenu(const ElementItem& item, const QRect& rectInPanel) {
    if (!m_dropdownOpener)
        return;
    QVector<EditorDropdownItem> menu;
    if (item.kind == ElementItem::Sticker) {
        menu.append({1, item.favorite ? QStringLiteral("Quitar de favoritos") : QStringLiteral("Añadir a favoritos"),
                     {}, QStringLiteral("star"), QStringLiteral("ui")});
        menu.append({2, QStringLiteral("Eliminar sticker"), {}, QStringLiteral("trash"), QStringLiteral("ui"), true, true});
    } else if (item.kind == ElementItem::Photo && m_tab == Seals) {
        menu.append({5, QStringLiteral("Eliminar sello"), {}, QStringLiteral("trash"), QStringLiteral("ui"), false, true});
    } else if (item.kind == ElementItem::Photo) {
        menu.append({item.own ? 2 : 4, item.own ? QStringLiteral("Eliminar imagen") : QStringLiteral("Quitar de recientes"),
                     {}, item.own ? QStringLiteral("trash") : QStringLiteral("x"), QStringLiteral("ui"), false, item.own});
    } else if (item.kind == ElementItem::Seal && item.own) {
        menu.append({3, QStringLiteral("Eliminar sello"), {}, QStringLiteral("trash"), QStringLiteral("ui"), false, true});
    } else {
        return;
    }
    m_menuAnchor->setGeometry(rectInPanel);
    m_dropdownOpener(m_menuAnchor, menu, [this, item](int action) {
        if (action == 1) {
            toggleFavoriteSticker(item.id);
        } else if (action == 2) {
            removePackFile(item.id);
        } else if (action == 3) {
            QStringList mine = readAppSetting(kMySealsKey).toStringList();
            mine.removeAll(item.color.name() + QLatin1Char('|') + item.text);
            writeAppSetting(kMySealsKey, mine);
        } else if (action == 4) {
            m_loose.removeAll(item.id);
            writeAppSetting(kLooseImagesKey, m_loose);
        } else if (action == 5) {
            removeSavedSeal(item.id);
        }
        syncFromCanvas();
    });
}

bool EditorElementsPanel::isAnimated(const QString& path) {
    const auto it = m_animated.constFind(path);
    if (it != m_animated.constEnd())
        return *it;
    bool moves = false;
    if (path.endsWith(QLatin1String(".webp"), Qt::CaseInsensitive)) {
        // La cabecera descarta casi todas sin abrir la imagen; las demás se confirman contando cuadros.
        QFile f(path);
        const QByteArray head = f.open(QIODevice::ReadOnly) ? f.read(21) : QByteArray();
        moves = head.size() == 21 && head.mid(12, 4) == "VP8X" && (head.at(20) & 0x02)
            && QImageReader(path).imageCount() > 1;
    } else if (path.endsWith(QLatin1String(".gif"), Qt::CaseInsensitive)) {
        moves = QImageReader(path).imageCount() > 1;
    }
    m_animated.insert(path, moves);
    return moves;
}

QPixmap EditorElementsPanel::makeThumb(const QString& key) {
    const QString body = key.mid(1);
    if (const QChar kind = key.at(0); kind != QLatin1Char('z'))
        return ElementsThumbs::fromFile(body, int(std::ceil((kind == QLatin1Char('p') ? 104.0 : 80.0) * devicePixelRatioF())));
    const ThemeConfig theme = getThemeConfig(m_dark ? ThemeId::DarkBoard : ThemeId::PaperLight);
    // Sello: tema, #rrggbb y texto.
    return renderSealThumbnail(body.mid(8), inkOnPanel(QColor(body.mid(1, 7)), m_pal), QSize(), theme);
}

} // namespace finily
