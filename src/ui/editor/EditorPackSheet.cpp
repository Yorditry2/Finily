#include "ui/editor/EditorPackSheet.h"

#include "ui/UiIcons.h"
#include "ui/editor/ElementsThumbs.h"

#include <QDragEnterEvent>
#include <QMimeData>
#include <QPainter>
#include <QSignalBlocker>
#include <QTemporaryDir>
#include <QUrl>

#include <cmath>

namespace finily {

namespace {
constexpr int kSide = 24, kFieldH = 44, kColumns = 5;
constexpr qreal kGap = 10.0;
} // namespace

// Las imágenes elegidas, con «+» delante y una × en cada una.
class PackGrid : public EditorScrollView {
public:
    explicit PackGrid(QWidget* parent) : EditorScrollView(parent) {
        m_thumbs.make = [this](const QString& path) { return ElementsThumbs::fromFile(path, int(std::ceil(110.0 * devicePixelRatioF()))); };
        m_thumbs.ready = [this] { update(); };
    }

    std::function<void()> onAdd;
    std::function<void(int index)> onRemove;

    void setFiles(const QStringList& files, const QString& hint) {
        m_files = files;
        m_hint = hint;
        const int rows = int(files.size() + kColumns) / kColumns;
        setContentHeight(files.isEmpty() ? height() : rows * (cell() + kGap) + 14.0);
        update();
    }
    void release() {
        m_files.clear();
        m_thumbs.clear();
    }

protected:
    void paintContent(QPainter& p, const QRectF& visible) override {
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const QRectF add = tile(0);
        QPen dashes(m_hover == 0 ? m_pal.accent : m_pal.text2, 1.2);
        dashes.setDashPattern({4.0, 4.0});
        p.setPen(dashes);
        p.setBrush(m_hover == 0 ? m_pal.hover : QColor(Qt::transparent));
        p.drawRoundedRect(add.adjusted(1.0, 1.0, -1.0, -1.0), 16.0, 16.0);
        const qreal lift = m_files.isEmpty() ? 26.0 : 0.0;
        paintUiIcon(&p, QRectF(add.center() - QPointF(13.0, 13.0 + lift), QSizeF(26.0, 26.0)), QStringLiteral("plus"), m_pal.accentText);
        if (m_files.isEmpty()) {
            p.setFont(editorFont(15.0, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(add.adjusted(24.0, add.height() * 0.5, -24.0, 0.0), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, m_hint);
        }
        for (int i = 0; i < m_files.size(); ++i) {
            const QRectF r = tile(i + 1);
            if (!r.intersects(visible))
                continue;
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.fill1);
            p.drawRoundedRect(r, 14.0, 14.0);
            if (const QPixmap* pm = m_thumbs.get(m_files.at(i)); pm && !pm->isNull()) {
                const QRectF box = r.adjusted(8.0, 8.0, -8.0, -8.0);
                const QSizeF fit = QSizeF(pm->size()).scaled(box.size(), Qt::KeepAspectRatio);
                p.drawPixmap(QRectF(box.center() - QPointF(fit.width() * 0.5, fit.height() * 0.5), fit), *pm, QRectF(pm->rect()));
            }
            const QRectF x = cross(r).adjusted(4.0, 4.0, -4.0, -4.0);
            p.setPen(Qt::NoPen);
            p.setBrush(m_hover == i + 1 ? QColor(200, 40, 50) : QColor(20, 20, 24, 170));
            p.drawEllipse(x);
            paintUiIcon(&p, x.adjusted(5.0, 5.0, -5.0, -5.0), QStringLiteral("x"), Qt::white);
        }
    }
    int itemAt(const QPointF& pos) const override {
        if (tile(0).contains(pos))
            return 0;
        for (int i = 0; i < m_files.size(); ++i)
            if (cross(tile(i + 1)).contains(pos))
                return i + 1;
        return -1;
    }
    void itemTapped(int index) override { index == 0 ? onAdd() : onRemove(index - 1); }

private:
    qreal cell() const { return (width() - 2.0 * kSide - (kColumns - 1) * kGap) / kColumns; }
    QRectF tile(int i) const {
        if (m_files.isEmpty())
            return {qreal(kSide), 0.0, width() - 2.0 * kSide, height() - 24.0};
        return {kSide + (i % kColumns) * (cell() + kGap), (i / kColumns) * (cell() + kGap), cell(), cell()};
    }
    static QRectF cross(const QRectF& tile) { return {tile.right() - 30.0, tile.top(), 30.0, 30.0}; }

    ElementsThumbs m_thumbs;
    QStringList m_files;
    QString m_hint;
};

EditorPackSheet::EditorPackSheet(QWidget* parent)
    : EditorSheet(QSize(600, 560), {}, QStringLiteral("Crear"), true, parent) {
    setAcceptDrops(true);
    m_name = new EditorSearchField({}, m_card);
    m_name->setLook(18.0, 0.0, 16);
    m_name->setFont(editorFont(16.0, QFont::Medium));
    m_name->setMaxLength(40);
    connect(m_name, &EditorSearchField::escapePressed, this, &EditorSheet::closeSheet);
    connect(m_name, &QLineEdit::textChanged, this, &EditorPackSheet::refresh);
    connect(m_name, &QLineEdit::returnPressed, this, &EditorPackSheet::save);
    connect(this, &EditorSheet::accepted, this, &EditorPackSheet::save);

    m_remove = new EditorIconButton(QStringLiteral("trash"), QStringLiteral("ui"), m_card);
    m_remove->setFixedSize(kFieldH, kFieldH);
    m_remove->setDanger(true);
    connect(m_remove, &EditorIconButton::clicked, this, [this] {
        removeMediaPack(m_kind, m_before);
        closeSheet();
        emit removed();
        emit message(QStringLiteral("«%1» está en la papelera").arg(m_before));
    });

    m_grid = new PackGrid(m_card);
    m_grid->onAdd = [this] { addFiles(askPackFiles(window(), m_kind)); };
    m_grid->onRemove = [this](int i) {
        m_files.removeAt(i);
        refresh();
    };
}

EditorPackSheet::~EditorPackSheet() = default;

void EditorPackSheet::openPack(PackKind kind, const MediaPack& pack) {
    m_kind = kind;
    m_before = pack.name;
    m_files = pack.files;
    const bool stickers = kind == PackKind::Stickers, isNew = m_before.isEmpty();
    setSheetTitle(stickers ? (isNew ? QStringLiteral("Nuevo paquete") : QStringLiteral("Editar paquete"))
                           : (isNew ? QStringLiteral("Nueva sección") : QStringLiteral("Editar sección")));
    m_actionBtn->setText(isNew ? QStringLiteral("Crear") : QStringLiteral("Guardar"));
    m_name->setPlaceholderText(stickers ? QStringLiteral("Nombre del paquete") : QStringLiteral("Nombre: Historia, Física, Mapas…"));
    m_remove->setVisible(!isNew);
    {
        const QSignalBlocker blocker(m_name);
        m_name->setText(m_before);
    }
    openSheet();
    refresh();
    if (isNew)
        m_name->setFocus();
}

void EditorPackSheet::addFiles(const QStringList& picked) {
    if (picked.isEmpty())
        return;
    if (!m_unpacked)
        m_unpacked = std::make_unique<QTemporaryDir>();
    QString name = m_name->text().trimmed();
    for (const QString& path : packImages(picked, *m_unpacked, &name))
        if (!m_files.contains(path))
            m_files.append(path);
    m_name->setText(name);
    refresh();
}

void EditorPackSheet::setPackName(const QString& name) {
    m_name->setText(name);
}

void EditorPackSheet::applyEditorTheme(bool dark) {
    EditorSheet::applyEditorTheme(dark);
    m_name->applySearchTheme(dark);
    m_remove->applyEditorTheme(dark);
    m_grid->applyEditorTheme(dark);
}

void EditorPackSheet::layoutBody(const QRect& body) {
    const int trash = m_before.isEmpty() ? 0 : kFieldH + 8;
    m_name->setGeometry(kSide, body.top() + 4, body.width() - 2 * kSide - trash, kFieldH);
    m_remove->move(body.width() - kSide - kFieldH, body.top() + 4);
    const int top = body.top() + kFieldH + 24;
    m_grid->setGeometry(0, top, body.width(), body.bottom() - top);
    refresh();
}

void EditorPackSheet::hideEvent(QHideEvent* event) {
    EditorSheet::hideEvent(event);
    m_grid->release();
    m_files.clear();
    m_unpacked.reset();
}

void EditorPackSheet::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void EditorPackSheet::dropEvent(QDropEvent* event) {
    QStringList files;
    for (const QUrl& url : event->mimeData()->urls())
        if (url.isLocalFile())
            files.append(url.toLocalFile());
    event->acceptProposedAction();
    addFiles(files);
}

void EditorPackSheet::refresh() {
    m_actionBtn->setActive(!cleanPackName(m_name->text()).isEmpty());
    m_grid->setFiles(m_files, m_kind == PackKind::Stickers
        ? QStringLiteral("Toca para elegir tus imágenes o arrástralas aquí.\nTambién sirven los paquetes de WhatsApp.")
        : QStringLiteral("Toca para elegir tus imágenes o arrástralas aquí."));
}

void EditorPackSheet::save() {
    const QString name = cleanPackName(m_name->text());
    if (name.isEmpty())
        return;
    if (name.compare(m_before, Qt::CaseInsensitive) != 0 && mediaPackExists(m_kind, name)) {
        emit message(QStringLiteral("Ya tienes «%1». Ponle otro nombre").arg(name));
        return;
    }
    if (!saveMediaPack(m_kind, m_before, name, m_files))
        emit message(QStringLiteral("Algunas imágenes no se pudieron guardar"));
    closeSheet();
    emit saved(m_kind, name);
}

} // namespace finily
