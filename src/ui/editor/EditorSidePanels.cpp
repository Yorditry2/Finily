#include "ui/editor/EditorSidePanels.h"

#include "core/Utils.h"
#include "ui/CanvasWidget.h"
#include "ui/FileDialogs.h"
#include "ui/UiIcons.h"
#include "ui/editor/ElementsThumbs.h"
#include "engine/StoreCatalog.h"

#include <QFileInfo>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSignalBlocker>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

namespace finily {

// ---------------- EditorElementsPanel ----------------

namespace {
constexpr int kElW = 372, kSide = 16;
constexpr int kSearchTop = 14, kSearchH = 38, kHeadTop = 58, kHeadH = 44, kFootH = 48, kCloseW = 32;
constexpr qreal kRowH = 64.0;
const QString kLastFolder = QStringLiteral("elements/lastFolder"); // desde la primera

struct ElementItem {
    enum Kind { Folder, Image, Drawing, Note };
    Kind kind = Note;
    QRectF rect;
    QString path; // o el texto
};

void paintFitted(QPainter& p, const QRectF& box, const QPixmap& pm) {
    if (pm.isNull())
        return;
    const QSizeF sc = QSizeF(pm.size()).scaled(box.size(), Qt::KeepAspectRatio);
    const QRectF to(box.center() - QPointF(sc.width() * 0.5, sc.height() * 0.5), sc);
    // Encogida a menos de la mitad, la línea fina sale a pedazos si no se promedia antes.
    const QSize px = (sc * p.device()->devicePixelRatioF()).toSize();
    const QPixmap small = px.width() * 2 < pm.width() ? pm.scaled(px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : pm;
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawPixmap(to, small, QRectF(small.rect()));
    p.restore();
}

QRectF folderNameRect(const QRectF& row) {
    return {row.left() + kSide + 68.0, row.top(), row.width() - kSide - 68.0 - 44.0, row.height()};
}

// El nombre se escribe en su sitio; Escape lo deja como estaba.
class NameField : public EditorSearchField {
public:
    explicit NameField(QWidget* parent) : EditorSearchField(QStringLiteral("Nombre"), parent) {}
    QColor accent;

protected:
    void keyPressEvent(QKeyEvent* e) override {
        if (e->key() != Qt::Key_Escape)
            return EditorSearchField::keyPressEvent(e);
        e->accept();
        emit escapePressed();
    }
    void paintEvent(QPaintEvent* e) override {
        EditorSearchField::paintEvent(e);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(accent, 1.5));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 9.25, 9.25);
    }
};

// De `columns` en `columns`, sin tarjetas.
QRectF gridCell(int i, int columns, qreal height, qreal top) {
    constexpr qreal side = 12.0, gap = 4.0;
    const qreal w = (kElW - 2.0 - 2.0 * side - (columns - 1) * gap) / columns;
    return {side + (i % columns) * (w + gap), top + (i / columns) * (height + gap), w, height};
}
} // namespace

class ElementsView : public EditorScrollView {
public:
    ElementsView(ElementsThumbs* thumbs, QWidget* parent) : EditorScrollView(parent), m_thumbs(thumbs) {
        setProperty("longPressMenu", true);
    }

    std::function<void(const QString& path, bool folder)> onTap;
    std::function<void(const QString& path, const QRect&)> onMenu;

    void setItems(QVector<ElementItem> items, qreal height) {
        m_items = std::move(items);
        setContentHeight(height);
        update();
    }
    // La pieza a la que se le escribe el nombre; vacía, la carpeta nueva.
    void setNaming(bool on, const QString& path) {
        m_naming = on;
        m_named = path;
        update();
    }
    QRectF itemRect(const QString& path) const {
        for (const ElementItem& it : m_items)
            if (it.kind != ElementItem::Note && it.path == path)
                return it.rect;
        return {};
    }
    void reveal(const QRectF& r) {
        if (r.top() < offset())
            scrollTo(r.top() - 24.0, true);
        else if (r.bottom() > offset() + height())
            scrollTo(r.bottom() - height() + 24.0, true);
    }
    void setPicking(bool on, const QStringList& picked) {
        m_picking = on;
        m_picked = picked;
        update();
    }

protected:
    void paintContent(QPainter& p, const QRectF& visible) override {
        for (int i = 0; i < m_items.size(); ++i) {
            const ElementItem& it = m_items.at(i);
            if (!it.rect.intersects(visible))
                continue;
            const QRectF r = it.rect;
            const bool picked = m_picking && m_picked.contains(it.path);
            if (it.kind == ElementItem::Note) {
                p.setFont(editorFont(15.0, QFont::Normal));
                p.setPen(m_pal.text2);
                p.drawText(r, Qt::AlignCenter | Qt::TextWordWrap, it.path);
                continue;
            }
            if (it.kind == ElementItem::Folder) {
                if (i == m_hover)
                    p.fillRect(r, m_pal.hover);
                p.fillRect(QRectF(kSide, r.bottom() - 1.0, r.width() - kSide, 1.0), m_pal.sep);
                const QRectF art(kSide, r.center().y() - 24.0, 56.0, 48.0);
                const QString cover = it.path.isEmpty() ? QString() : elementsCover(it.path);
                if (cover.isEmpty())
                    paintUiIcon(&p, QRectF(art.center() - QPointF(14.0, 14.0), QSizeF(28.0, 28.0)), QStringLiteral("folder"), m_pal.text2);
                else if (const QPixmap* pm = m_thumbs->get(cover))
                    paintFitted(p, art, *pm);
                if (m_naming && it.path == m_named)
                    continue; // encima está el campo
                p.setFont(editorFont(15.0, QFont::Normal));
                p.setPen(m_pal.text);
                const QRectF name = folderNameRect(r);
                p.drawText(name, Qt::AlignLeft | Qt::AlignVCenter,
                           p.fontMetrics().elidedText(elements::title(it.path), Qt::ElideRight, int(name.width())));
                const QPointF end(r.right() - 24.0, r.center().y());
                if (m_picking)
                    paintMark(p, end, picked);
                else
                    paintUiIcon(&p, QRectF(end - QPointF(9.0, 9.0), QSizeF(18.0, 18.0)), QStringLiteral("chevR"), m_pal.text2);
                continue;
            }
            if (i == m_hover || picked) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.hover);
                p.drawRoundedRect(r, 10.0, 10.0);
            }
            if (const QPixmap* pm = m_thumbs->get(it.path))
                paintFitted(p, r.adjusted(6.0, 6.0, -6.0, -6.0), *pm);
            if (m_picking)
                paintMark(p, r.topRight() + QPointF(-14.0, 14.0), picked);
        }
    }
    int itemAt(const QPointF& pos) const override {
        for (int i = 0; i < m_items.size(); ++i)
            if (m_items.at(i).kind != ElementItem::Note && !m_items.at(i).path.isEmpty() && m_items.at(i).rect.contains(pos))
                return i;
        return -1;
    }
    void itemTapped(int i) override {
        const ElementItem it = m_items.at(i);
        onTap(it.path, it.kind == ElementItem::Folder);
    }
    void itemMenu(int i) override {
        const ElementItem it = m_items.at(i);
        onMenu(it.path, it.rect.translated(x(), y() - offset()).toRect());
    }

private:
    void paintMark(QPainter& p, const QPointF& center, bool on) const {
        p.setPen(on ? Qt::NoPen : QPen(m_pal.text2, 1.5));
        p.setBrush(on ? m_pal.accent : m_pal.panel);
        p.drawEllipse(center, 10.0, 10.0);
        if (on)
            paintUiIcon(&p, QRectF(center - QPointF(7.0, 7.0), QSizeF(14.0, 14.0)), QStringLiteral("check"), Qt::white);
    }
    QString elementsCover(const QString& folder) const {
        auto it = m_covers.constFind(folder);
        return it == m_covers.constEnd() ? *m_covers.insert(folder, elements::cover(folder)) : *it;
    }

public:
    void forgetCovers() { m_covers.clear(); }

private:
    ElementsThumbs* m_thumbs;
    QVector<ElementItem> m_items;
    mutable QHash<QString, QString> m_covers;
    bool m_picking = false;
    QStringList m_picked;
    bool m_naming = false;
    QString m_named;
};

EditorElementsPanel::EditorElementsPanel(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas),
      m_thumbs(std::make_unique<ElementsThumbs>()) {
    setCornerRadius(tokens::radius::Window);
    setMouseTracking(true);
    hide();

    m_close = new EditorIconButton(QStringLiteral("x"), QStringLiteral("ui"), this);
    m_close->setFixedSize(kCloseW, kCloseW);
    connect(m_close, &EditorIconButton::clicked, this, &EditorElementsPanel::closeRequested);

    m_search = new EditorSearchField(QStringLiteral("Buscar"), this);
    m_search->setFixedHeight(kSearchH);
    m_search->setLook(12.0, 18.0, kSearchH / 2);
    m_search->setFont(editorFont(15.0, QFont::Medium));
    connect(m_search, &EditorSearchField::escapePressed, this, [this] {
        if (!goBack())
            emit closeRequested();
    });
    connect(m_search, &QLineEdit::textChanged, this, [this] {
        stopNaming();
        m_view->scrollTo(0.0, false);
        rebuild();
    });

    m_view = new ElementsView(m_thumbs.get(), this);
    m_view->onTap = [this](const QString& path, bool folder) { tapped(path, folder); };
    m_view->onMenu = [this](const QString& path, const QRect& r) { openItemMenu(path, r); };

    m_name = new NameField(m_view);
    m_name->setFixedHeight(36);
    m_name->setLook(12.0, 0.0, 10);
    m_name->setSolid(true);
    m_name->setFont(editorFont(15.0, QFont::Normal));
    m_name->setMaxLength(40);
    m_name->hide();
    connect(m_name, &EditorSearchField::escapePressed, this, &EditorElementsPanel::stopNaming);
    connect(m_name, &QLineEdit::editingFinished, this, &EditorElementsPanel::finishNaming); // Intro o tocar fuera
    connect(m_view, &EditorScrollView::scrolled, this, &EditorElementsPanel::placeName);

    m_thumbs->make = [this](const QString& path) { return makeThumb(path); };
    m_thumbs->ready = [this] { m_view->update(); };

    m_menuAnchor = new QWidget(this);
    m_menuAnchor->hide();

    connect(&StoreCatalog::instance(), &StoreCatalog::packInstalled, this, [this] {
        if (isVisible())
            refresh();
    });
}

EditorElementsPanel::~EditorElementsPanel() = default;

void EditorElementsPanel::setDropdownOpener(DropdownRequestFn fn) {
    m_dropdownOpener = std::move(fn);
}

void EditorElementsPanel::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_close->applyEditorTheme(dark);
    m_search->applySearchTheme(dark);
    m_name->applySearchTheme(dark);
    static_cast<NameField*>(m_name)->accent = m_pal.accent;
    m_view->applyEditorTheme(dark);
    m_thumbs->clear(); // la tinta de los dibujos cambia con el panel
    update();
}

void EditorElementsPanel::prepareToOpen() {
    m_dropped = 0;
    m_mode = Mode::Use;
    m_picked.clear();
    stopNaming();
    {
        const QSignalBlocker blocker(m_search);
        m_search->clear();
    }
    openFolder(elements::root() + readAppSetting(kLastFolder).toString());
}

void EditorElementsPanel::openFolder(const QString& path) {
    const QString before = m_folder;
    m_folder = elements::isFolder(path) ? path : elements::root();
    stopNaming();
    if (searching()) {
        const QSignalBlocker blocker(m_search);
        m_search->clear();
    }
    if (m_mode == Mode::Pick)
        setMode(Mode::Use);
    if (m_mode == Mode::Use)
        writeAppSetting(kLastFolder, m_folder.mid(elements::root().size()));
    m_view->stopSlide();
    m_view->scrollTo(0.0, false);
    refresh();
    if (isVisible() && before != m_folder)
        m_view->slideIn(m_folder.size() > before.size() ? 1 : -1);
}

bool EditorElementsPanel::goBack() {
    if (m_naming)
        stopNaming();
    else if (searching())
        m_search->clear();
    else if (m_mode == Mode::Pick)
        setMode(Mode::Use);
    else if (m_folder != elements::root())
        openFolder(QFileInfo(m_folder).path());
    else if (m_mode == Mode::Move)
        setMode(Mode::Use);
    else
        return false;
    return true;
}

void EditorElementsPanel::refresh() {
    if (!elements::isFolder(m_folder))
        m_folder = elements::root();
    m_picked.removeIf([](const QString& path) { return !QFileInfo::exists(path); });
    m_view->forgetCovers();
    m_thumbs->clear();
    rebuild();
}

bool EditorElementsPanel::searching() const {
    return !m_search->text().trimmed().isEmpty();
}

void EditorElementsPanel::search(const QString& text) {
    m_search->setText(text);
}

void EditorElementsPanel::focusSearch() {
    m_search->setFocus();
    m_search->selectAll();
}

void EditorElementsPanel::setMode(Mode mode) {
    m_mode = mode;
    if (mode == Mode::Use)
        m_picked.clear();
    rebuild();
}

void EditorElementsPanel::startPicking(const QStringList& picked) {
    m_picked = picked;
    stopNaming();
    setMode(Mode::Pick);
}

void EditorElementsPanel::startMove(const QStringList& paths) {
    if (paths.isEmpty())
        return;
    stopNaming();
    m_search->clear();
    m_picked = paths;
    // Desde donde está abierto: si se está en Triángulos, ya es ahí.
    if (!elements::canMoveInto(paths, m_folder))
        m_folder = elements::root();
    setMode(Mode::Move);
    m_view->scrollTo(0.0, false);
}

void EditorElementsPanel::startNaming(const QString& path) {
    finishNaming();
    QString text = elements::title(path);
    if (path.isEmpty()) {
        const QString base = QStringLiteral("Carpeta nueva");
        text = base;
        for (int n = 2; QFileInfo::exists(m_folder + QLatin1Char('/') + text); ++n)
            text = base + QStringLiteral(" %1").arg(n);
        m_view->scrollTo(0.0, false); // nace arriba
    }
    m_naming = true;
    m_renaming = path;
    m_name->setText(text);
    rebuild();
    m_view->reveal(m_view->itemRect(path));
    m_name->show();
    m_name->raise();
    m_name->setFocus();
    m_name->selectAll();
}

void EditorElementsPanel::stopNaming() {
    if (!m_naming)
        return;
    m_naming = false;
    m_renaming.clear();
    const bool typing = m_name->hasFocus();
    m_name->hide();
    if (typing && m_canvas)
        m_canvas->setFocus(); // los atajos vuelven a funcionar
    rebuild();
}

void EditorElementsPanel::placeName() {
    if (!m_naming)
        return;
    const QRectF r = m_view->itemRect(m_renaming).translated(0.0, -m_view->offset());
    const qreal h = m_name->height();
    if (m_renaming.isEmpty() || elements::isFolder(m_renaming)) {
        const QRectF name = folderNameRect(r);
        m_name->setGeometry(QRectF(name.left() - 14.0, r.center().y() - h * 0.5, name.width() + 40.0, h).toRect());
    } else { // las piezas no llevan el nombre escrito: se pone al pie
        const qreal w = std::max(190.0, r.width());
        m_name->setGeometry(QRectF(std::clamp(r.center().x() - w * 0.5, 12.0, m_view->width() - w - 12.0), r.bottom() - h, w, h).toRect());
    }
}

void EditorElementsPanel::finishNaming() {
    if (!m_naming)
        return;
    if (m_name->text().trimmed().isEmpty())
        return stopNaming();
    const QString path = m_renaming.isEmpty() ? elements::createFolder(m_folder, m_name->text())
                                              : elements::rename(m_renaming, m_name->text());
    if (path.isEmpty()) {
        if (!m_name->hasFocus())
            stopNaming();
        return emit message(tr("Ya hay algo con ese nombre"));
    }
    stopNaming();
    if (m_mode == Mode::Pick)
        setMode(Mode::Use);
    refresh();
    m_view->reveal(m_view->itemRect(path));
}

void EditorElementsPanel::removeItems(const QStringList& paths) {
    const elements::Removed gone = elements::remove(paths);
    setMode(Mode::Use);
    refresh();
    if (!gone.isEmpty())
        emit removed(gone);
}

void EditorElementsPanel::resizeEvent(QResizeEvent* event) {
    EditorGlassCard::resizeEvent(event);
    relayout();
}

void EditorElementsPanel::relayout() {
    const int inner = width() - 2 * kSide;
    m_close->move(width() - 12 - kCloseW, kSearchTop + (kSearchH - kCloseW) / 2);
    m_search->setGeometry(kSide, kSearchTop, inner - kCloseW - 4, kSearchH);
    const int body = kHeadTop + (searching() ? 2 : kHeadH);
    m_view->setGeometry(1, body, width() - 2, std::max(1, height() - kFootH - body));
    placeName();
    update();
}

// Lo que se toca en la cabecera y en el pie, según lo que se esté haciendo.
QVector<EditorElementsPanel::Button> EditorElementsPanel::buttons() const {
    QVector<Button> out;
    const QFontMetricsF fm(editorFont(15.0, QFont::Medium));
    const bool inRoot = m_folder == elements::root();
    qreal right = width() - kSide;
    const auto head = [&](Action action, const QString& text) {
        const qreal w = fm.horizontalAdvance(text);
        out.append({action, QRectF(right - w, kHeadTop, w, kHeadH), text});
        right -= w + 18.0;
    };
    if (!searching()) {
        if (m_mode == Mode::Pick)
            head(Done, QStringLiteral("Listo"));
        else
            head(Add, m_mode == Mode::Move ? QStringLiteral("Carpeta nueva") : QStringLiteral("Agregar"));
        if (m_mode == Mode::Use)
            head(Edit, QStringLiteral("Editar"));
        if (!inRoot)
            out.append({Back, QRectF(8.0, kHeadTop, right - 8.0, kHeadH), elements::title(m_folder)});
    }
    const qreal top = height() - qreal(kFootH), h = kFootH - 1.0;
    if (m_mode == Mode::Use) {
        out.append({Store, QRectF(1.0, top, width() - 2.0, h), QStringLiteral("Tienda")});
    } else if (m_mode == Mode::Move) {
        out.append({CancelMove, QRectF(1.0, top, width() / 2.0 - 1.0, h), QStringLiteral("Cancelar")});
        out.append({MoveHere, QRectF(width() / 2.0, top, width() / 2.0 - 1.0, h), QStringLiteral("Mover aquí"),
                    !searching() && elements::canMoveInto(m_picked, m_folder)});
    } else {
        const qreal w = (width() - 2.0) / 3.0;
        out.append({MovePicked, QRectF(1.0, top, w, h), QStringLiteral("Mover"), !m_picked.isEmpty()});
        out.append({RenamePicked, QRectF(1.0 + w, top, w, h), QStringLiteral("Nombre"), m_picked.size() == 1});
        out.append({RemovePicked, QRectF(1.0 + 2.0 * w, top, w, h), QStringLiteral("Eliminar"), !m_picked.isEmpty()});
    }
    return out;
}

void EditorElementsPanel::press(Action action) {
    switch (action) {
    case Back: goBack(); break;
    case Edit: startPicking(); break;
    case Done: setMode(Mode::Use); break;
    case Add:
        if (m_mode == Mode::Move)
            startNaming({});
        else
            for (const Button& b : buttons())
                if (b.action == Add)
                    openAddMenu(b.rect.toRect());
        break;
    case Store: emit storeRequested(); break;
    case MovePicked: startMove(m_picked); break;
    case RenamePicked: startNaming(m_picked.first()); break;
    case RemovePicked: removeItems(QStringList(m_picked)); break;
    case CancelMove: setMode(Mode::Use); break;
    case MoveHere: {
        const QStringList paths = m_picked;
        const bool all = elements::move(paths, m_folder).size() == paths.size();
        setMode(Mode::Use);
        openFolder(m_folder);
        emit message(all ? tr("Movido a %1").arg(m_folder == elements::root() ? QStringLiteral("Elementos") : elements::title(m_folder))
                         : tr("No se pudo mover todo"));
        break;
    }
    }
}

void EditorElementsPanel::mouseMoveEvent(QMouseEvent* event) {
    int now = 0;
    for (const Button& b : buttons())
        if (b.on && b.rect.contains(event->position()))
            now = b.action;
    if (now == m_hover)
        return;
    m_hover = now;
    setCursor(now ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void EditorElementsPanel::leaveEvent(QEvent*) {
    m_hover = 0;
    setCursor(Qt::ArrowCursor);
    update();
}

void EditorElementsPanel::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    for (const Button& b : buttons())
        if (b.on && b.rect.contains(event->position()))
            return press(b.action);
}

void EditorElementsPanel::hideEvent(QHideEvent* event) {
    if (m_thumbs)
        m_thumbs->clear();
    EditorGlassCard::hideEvent(event);
}

void EditorElementsPanel::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF foot(1.0, height() - qreal(kFootH), width() - 2.0, kFootH - 1.0);
    QPainterPath card;
    card.addRoundedRect(QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0), tokens::radius::Window - 1.0, tokens::radius::Window - 1.0);
    if (!searching() && m_folder == elements::root()) {
        p.setFont(editorFont(20.0, QFont::DemiBold));
        p.setPen(m_pal.text);
        p.drawText(QRectF(kSide, kHeadTop, width(), kHeadH), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Elementos"));
    }
    for (const Button& b : buttons()) {
        const bool hovered = m_hover == b.action;
        if (b.action == Back) {
            paintUiIcon(&p, QRectF(b.rect.left() + 2.0, b.rect.center().y() - 10.0, 20.0, 20.0), QStringLiteral("chevL"), m_pal.accentText);
            p.setFont(editorFont(17.0, QFont::DemiBold));
            p.setPen(hovered ? m_pal.accentText : m_pal.text);
            const QRectF name = b.rect.adjusted(26.0, 0.0, 0.0, 0.0);
            p.drawText(name, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(b.text, Qt::ElideRight, int(name.width())));
            continue;
        }
        const bool inFoot = b.rect.top() >= foot.top();
        if (hovered && inFoot) {
            QPainterPath area;
            area.addRect(b.rect);
            p.fillPath(card.intersected(area), m_pal.hover);
        }
        QColor ink = b.action == RemovePicked ? m_pal.danger : m_pal.accentText;
        if (!b.on)
            ink.setAlphaF(0.35f);
        p.setFont(editorFont(15.0, QFont::Medium));
        p.setPen(ink);
        if (b.action == Store) {
            p.drawText(b.rect.adjusted(kSide, 0.0, -kSide, 0.0), Qt::AlignLeft | Qt::AlignVCenter, b.text);
            paintUiIcon(&p, QRectF(b.rect.right() - kSide - 18.0, b.rect.center().y() - 9.0, 18.0, 18.0), QStringLiteral("chevR"), ink);
        } else {
            p.drawText(b.rect, Qt::AlignCenter, b.text);
        }
    }
    p.fillRect(QRectF(foot.left(), foot.top(), foot.width(), 1.0), m_pal.sep);
}

void EditorElementsPanel::rebuild() {
    elements::Folder in = searching() ? elements::find(m_search->text()) : elements::list(m_folder);
    if (m_mode == Mode::Move) {
        in.items.clear();
        in.folders.removeIf([this](const QString& path) { return m_picked.contains(path); });
    }
    QVector<ElementItem> items;
    qreal y = 2.0;
    if (m_naming && m_renaming.isEmpty())
        in.folders.prepend(QString()); // la que se está creando
    for (const QString& path : std::as_const(in.folders)) {
        items.append({ElementItem::Folder, QRectF(0.0, y, kElW - 2.0, kRowH), path});
        y += kRowH;
    }
    if (!in.folders.isEmpty())
        y += 12.0;
    // Los dibujos, anchos para que se lean; las imágenes, de cuatro en cuatro.
    const auto firstImage = std::find_if(in.items.cbegin(), in.items.cend(), [](const QString& path) { return !elements::isDrawing(path); });
    const auto grid = [&](auto from, auto to, ElementItem::Kind kind, int columns, qreal height) {
        for (auto it = from; it != to; ++it)
            items.append({kind, gridCell(int(it - from), columns, height, y), *it});
        if (from != to)
            y = items.last().rect.bottom() + 10.0;
    };
    const bool loose = !searching() && m_folder == elements::root();
    grid(in.items.cbegin(), firstImage, ElementItem::Drawing, loose ? 3 : 2, loose ? 88.0 : 112.0);
    grid(firstImage, in.items.cend(), ElementItem::Image, 4, 84.0);
    if (items.isEmpty() && m_mode != Mode::Move) {
        items.append({ElementItem::Note, QRectF(40.0, 48.0, kElW - 82.0, 44.0),
                      searching() ? QStringLiteral("No hay nada con ese nombre.") : QStringLiteral("Aquí no hay nada todavía.")});
        y = 100.0;
    }
    m_view->setItems(std::move(items), y + 6.0);
    m_view->setPicking(m_mode == Mode::Pick, m_picked);
    m_view->setNaming(m_naming, m_renaming);
    relayout();
}

void EditorElementsPanel::tapped(const QString& path, bool folder) {
    if (m_mode == Mode::Pick) {
        if (!m_picked.removeOne(path))
            m_picked.append(path);
        stopNaming();
        m_view->setPicking(true, m_picked);
        update();
    } else if (folder) {
        openFolder(path);
    } else {
        place(path);
    }
}

// El lienzo inserta en su centro: se corre un instante la vista para que ese centro sea el sitio libre.
void EditorElementsPanel::place(const QString& path) {
    if (!m_canvas)
        return;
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
    const bool done = m_canvas->insertElement(path);
    m_placing = false;
    if (m_dropPoint)
        m_canvas->setViewport(view);
    m_dropped += done; // el panel sigue abierto para poner varios
}

void EditorElementsPanel::openItemMenu(const QString& path, const QRect& rectInPanel) {
    if (!m_dropdownOpener || m_mode != Mode::Use)
        return;
    enum { Rename = 1, Move, Remove };
    m_menuAnchor->setGeometry(rectInPanel);
    m_dropdownOpener(m_menuAnchor,
                     {{Move, QStringLiteral("Mover"), {}, QStringLiteral("folderMove")},
                      {Rename, QStringLiteral("Cambiar nombre"), {}, QStringLiteral("pen")},
                      {Remove, QStringLiteral("Eliminar"), {}, QStringLiteral("trash"), QStringLiteral("ui"), true, true}},
                     [this, path](int action) {
        if (action == Rename)
            startNaming(path);
        else if (action == Move)
            startMove({path});
        else if (action == Remove)
            removeItems({path});
    });
}

void EditorElementsPanel::openAddMenu(const QRect& rectInPanel) {
    if (!m_dropdownOpener)
        return;
    enum { Image = 1, NewFolder };
    m_menuAnchor->setGeometry(rectInPanel);
    m_dropdownOpener(m_menuAnchor,
                     {{Image, QStringLiteral("Imagen"), {}, QStringLiteral("img")},
                      {NewFolder, QStringLiteral("Carpeta"), {}, QStringLiteral("folderPlus")}},
                     [this](int action) { action == Image ? addImages() : startNaming({}); });
}

void EditorElementsPanel::addImages() {
    const QStringList picked = files::openMany(
        window(), QStringLiteral("Elegir imágenes"), QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
        QStringLiteral("Imágenes y paquetes de WhatsApp (*.png *.jpg *.jpeg *.webp *.gif *.bmp *.svg *.wastickers *.enc *.zip)"));
    if (picked.isEmpty())
        return;
    if (elements::addImages(m_folder, picked) == 0)
        emit message(tr("No se pudo abrir la imagen"));
    refresh();
}

QPixmap EditorElementsPanel::makeThumb(const QString& path) {
    const qreal dpr = devicePixelRatioF();
    if (!elements::isDrawing(path))
        return ElementsThumbs::fromFile(path, int(std::ceil(84.0 * dpr)));
    auto items = elements::loadDrawing(path);
    if (!items)
        return {};
    elements::adaptInks(*items, m_pal.panel);
    return QPixmap::fromImage(elements::renderDrawing(*items, int(std::ceil(164.0 * dpr)), !m_dark));
}

} // namespace finily
