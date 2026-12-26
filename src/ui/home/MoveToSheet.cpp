#include "ui/home/MoveToSheet.h"

#include "ui/UiIcons.h"
#include "ui/home/LibraryObjects.h"
#include "ui/home/SheetWidgets.h"

#include <QApplication>
#include <QFontMetrics>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include <algorithm>
#include <functional>

namespace finily {
namespace {

constexpr int kCardW = 560, kInnerW = 520;
constexpr int kCols = 3, kGap = 18;
constexpr int kFolderW = 140, kTileH = 152;
constexpr int kManyFolders = 9;

QFont moveFont(qreal px, QFont::Weight weight) {
    QFont f = QApplication::font();
    f.setPixelSize(qRound(px));
    f.setWeight(weight);
    return f;
}

} // namespace

// Rejilla de carpetas con «Nueva» al final.
class MoveGrid : public SheetPiece {
public:
    struct Tile {
        FolderMeta meta;
        QString parent; // «en Clases», si es subcarpeta
        QVector<QImage> sheets;
    };

    explicit MoveGrid(QWidget* parent = nullptr)
        : SheetPiece(parent) {
        setMouseTracking(true);
        setFixedWidth(kInnerW);
    }

    void setTiles(const QVector<Tile>& tiles) {
        m_all = tiles;
        setFilter({});
    }
    void setFilter(const QString& needle) {
        m_tiles.clear();
        for (const Tile& t : std::as_const(m_all))
            if (needle.isEmpty() || t.meta.name.contains(needle, Qt::CaseInsensitive))
                m_tiles.append(t);
        m_hover = -1;
        const int rows = (int(m_tiles.size()) + 1 + kCols - 1) / kCols;
        setFixedHeight(rows * kTileH + (rows - 1) * kGap);
        update();
    }

    QString firstMatch() const { return m_tiles.isEmpty() ? QString() : m_tiles.first().meta.relativePath; }

    std::function<void(const QString&)> onFolder;
    std::function<void()> onNew;

protected:
    QRectF tile(int i) const {
        const qreal w = (width() - (kCols - 1) * kGap) / qreal(kCols);
        return QRectF((i % kCols) * (w + kGap), (i / kCols) * (kTileH + kGap), w, kTileH);
    }
    int hit(const QPointF& pos) const {
        for (int i = 0; i <= m_tiles.size(); ++i)
            if (tile(i).contains(pos))
                return i;
        return -1;
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        begin(p);
        const qreal scale = kFolderW / libobj::folderRect({}).width();
        for (int i = 0; i <= m_tiles.size(); ++i) {
            const QRectF r = tile(i);
            const bool isNew = i == m_tiles.size();
            const qreal base = r.top() + 116;
            if (isNew) {
                QPen dash(i == m_hover ? m_c.accent : m_c.sep, 2.0);
                dash.setDashPattern({3, 2.5});
                p.setPen(dash);
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(QRectF(r.center().x() - 70, base - 100, 140, 100), 18, 18);
                paintUiIcon(&p, QRectF(r.center().x() - 11, base - 61, 22, 22), QStringLiteral("plus"), m_c.accent);
            } else {
                const Tile& f = m_tiles.at(i);
                p.save();
                p.translate(r.center().x(), base);
                p.scale(scale, scale);
                const qreal open = i == m_hover ? 1.0 : 0.0;
                libobj::paintFolder(p, {}, f.meta.colorIndex, f.meta.iconIndex, open, f.sheets);
                p.restore();
            }
            const QFont nf = moveFont(15, QFont::DemiBold);
            p.setFont(nf);
            p.setPen(m_c.text);
            const QString name = isNew ? QStringLiteral("Nueva") : m_tiles.at(i).meta.name;
            p.drawText(QRectF(r.left(), base + 6, r.width(), 20), Qt::AlignCenter,
                       QFontMetrics(nf).elidedText(name, Qt::ElideRight, int(r.width())));
            if (!isNew && !m_tiles.at(i).parent.isEmpty()) {
                const QFont pf = moveFont(12.5, QFont::Normal);
                p.setFont(pf);
                p.setPen(m_c.text2);
                p.drawText(QRectF(r.left(), base + 24, r.width(), 14), Qt::AlignCenter,
                           QFontMetrics(pf).elidedText(m_tiles.at(i).parent, Qt::ElideRight, int(r.width())));
            }
        }
    }

    void setHover(int h) {
        if (h == m_hover)
            return;
        m_hover = h;
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    void mouseMoveEvent(QMouseEvent* e) override { setHover(hit(e->position())); }
    void leaveEvent(QEvent*) override { setHover(-1); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        const int i = e->button() == Qt::LeftButton ? hit(e->position()) : -1;
        if (i == m_tiles.size())
            onNew();
        else if (i >= 0)
            onFolder(m_tiles.at(i).meta.relativePath);
    }

private:
    QVector<Tile> m_all, m_tiles;
};

MoveToSheet::MoveToSheet(QWidget* parent)
    : GlassSheet(parent) {
    setCardWidth(kCardW);
    setBodyMargins(20, 0, 6, 4);
    bodyLayout()->setSpacing(12);

    m_search = makeSheetName(QStringLiteral("Buscar carpeta"), cardWidget());
    m_search->setFixedSize(kInnerW, 44);
    bodyLayout()->addWidget(m_search);

    QVBoxLayout* col = nullptr;
    m_scroll = makeSheetScroll(kInnerW, cardWidget(), &col);
    bodyLayout()->addWidget(m_scroll, 1);
    m_grid = new MoveGrid;
    m_grid->onFolder = [this](const QString& rel) { submit(rel); };
    m_grid->onNew = [this] {
        closeSheet(true);
        emit newFolderRequested();
    };
    col->addWidget(m_grid);
    m_out = new FormGroup;
    m_out->addRow(QStringLiteral("Sacar de la carpeta"));
    connect(m_out, &FormGroup::rowClicked, this, [this] { submit({}); });
    col->addSpacing(16);
    col->addWidget(m_out);
    col->addStretch(1);

    connect(m_search, &QLineEdit::textChanged, this, [this](const QString& text) { m_grid->setFilter(text.trimmed()); });
    connect(m_search, &QLineEdit::returnPressed, this, [this] { // Intro: la primera que coincide
        const QString rel = m_grid->firstMatch();
        if (!m_search->text().trimmed().isEmpty() && !rel.isEmpty())
            submit(rel);
    });
}

void MoveToSheet::submit(const QString& rel) {
    closeSheet(true);
    emit moveSubmitted(rel);
}

void MoveToSheet::openMove(const Request& request, const QVector<FolderMeta>& folders,
                           const QHash<QString, QVector<QImage>>& sheets, const HomePalette& pal, bool dark) {
    QVector<MoveGrid::Tile> tiles;
    for (const FolderMeta& f : folders) {
        const bool own = std::any_of(request.movingFolders.cbegin(), request.movingFolders.cend(), [&](const QString& m) {
            return f.relativePath == m || f.relativePath.startsWith(m + QLatin1Char('/'));
        });
        if (own || (!request.currentRel.isEmpty() && f.relativePath == request.currentRel))
            continue;
        const QString up = f.relativePath.section(QLatin1Char('/'), -2, -2);
        tiles.append({f, up.isEmpty() ? QString() : QStringLiteral("en %1").arg(up), sheets.value(f.relativePath)});
    }
    m_grid->setTiles(tiles);
    m_search->clear();
    m_search->setVisible(tiles.size() > kManyFolders);
    m_out->setVisible(request.insideFolder);

    configureHeader(request.count > 1 ? QStringLiteral("Mover %1").arg(request.count) : QStringLiteral("Mover"), {});
    const int content = m_grid->height() + 16 + 20 + (request.insideFolder ? 50 : 0) + (m_search->isHidden() ? 0 : 56);
    setCardHeight(std::min(62 + content + 6, 640));
    openSheet(pal, dark);
}

} // namespace finily
