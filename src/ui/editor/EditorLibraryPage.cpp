#include "ui/editor/EditorLibraryPage.h"

#include "core/FontCatalog.h"
#include "core/Utils.h"
#include "engine/MathRenderEngine.h"
#include "engine/SealLibrary.h"
#include "engine/StickerLibrary.h"
#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"

#include <QApplication>
#include <QCache>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QImageReader>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {

const QString kRecentFormulasSetting = QStringLiteral("formulas/recents");
const QString kRecentImagesSetting = QStringLiteral("editor/recentImages");
const QString kPacksOffSetting = QStringLiteral("elements/packsOff");

// Lo que espera en la Tienda la primera vez.
const QStringList kWaiting = {QStringLiteral("for:analitica"), QStringLiteral("for:estadistica"), QStringLiteral("for:razonamiento"),
                              QStringLiteral("for:calculo"), QStringLiteral("for:economia"),
                              QStringLiteral("sel:Ánimo"), QStringLiteral("sel:Examen")};

// Caché LRU acotada (máx. 8 MB) para miniaturas de fórmulas LaTeX y fichas vectoriales.
// Genera solo las tarjetas visibles al pintar, sin bloquear el desplazamiento.
class FormulasCacheImpl {
public:
    FormulasCacheImpl() : m_cache(8 * 1024) {}

    const QPixmap* get(const QString& key, const std::function<QPixmap()>& make) {
        if (const QPixmap* hit = m_cache.object(key))
            return hit;
        QPixmap pm = make();
        if (pm.isNull())
            return nullptr;
        const int costKb = std::max(1, int(qint64(pm.width()) * pm.height() * 4 / 1024));
        m_cache.insert(key, new QPixmap(std::move(pm)), costKb);
        return m_cache.object(key);
    }

    void clear() { m_cache.clear(); }

private:
    QCache<QString, QPixmap> m_cache;
};

} // namespace

QFont courseBadgeFont() {
    return makeCatalogFont(9, 20.0, true); // STIX, la de las fórmulas
}

bool libraryPackOn(const QString& id) {
    return !readAppSetting(kPacksOffSetting, kWaiting).toStringList().contains(id);
}

void setLibraryPackOn(const QString& id, bool on) {
    QStringList off = readAppSetting(kPacksOffSetting, kWaiting).toStringList();
    off.removeAll(id);
    if (!on)
        off.append(id);
    writeAppSetting(kPacksOffSetting, off);
}

class FormulasCache : public FormulasCacheImpl {};

// Fantasma flotante al arrastrar una fórmula o ficha desde el panel hacia la hoja.
class FormulaDragGhost final : public QWidget {
public:
    explicit FormulaDragGhost(QWidget* parent) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_TranslucentBackground);
        setFocusPolicy(Qt::NoFocus);
        hide();
    }

    void setPreview(const QPixmap& pm, bool dark) {
        m_pixmap = pm;
        m_dark = dark;
        const QSize sz = pm.isNull() ? QSize(96, 64)
            : QSize(std::clamp(int(pm.width() / pm.devicePixelRatio()) + 24, 96, 220),
                    std::clamp(int(pm.height() / pm.devicePixelRatio()) + 20, 64, 130));
        setFixedSize(sz);
        update();
    }

    void moveCenterTo(const QPoint& posInParent) {
        move(posInParent - QPoint(width() / 2, height() / 2));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const QRectF r = QRectF(rect()).adjusted(4.0, 4.0, -4.0, -4.0);
        p.setOpacity(0.92);
        const tokens::Palette tk = tokens::paletteFor(m_dark);
        p.setPen(QPen(tk.borderPop, 1.0));
        p.setBrush(tk.surface);
        p.drawRoundedRect(r, 14.0, 14.0);
        if (!m_pixmap.isNull()) {
            const QRectF box = r.adjusted(10.0, 8.0, -10.0, -8.0);
            const QSizeF logical = QSizeF(m_pixmap.size()) / m_pixmap.devicePixelRatio();
            const QSizeF scaled = logical.scaled(box.size(), Qt::KeepAspectRatio);
            const QRectF dst(box.center().x() - scaled.width() * 0.5,
                             box.center().y() - scaled.height() * 0.5,
                             scaled.width(), scaled.height());
            p.drawPixmap(dst, m_pixmap, QRectF(m_pixmap.rect()));
        }
    }

private:
    QPixmap m_pixmap;
    bool m_dark = false;
};

// El estilo de sello elegido en su pestaña.
static SealStyle sealStyle() {
    return static_cast<SealStyle>(std::clamp(readAppSetting(QStringLiteral("elements/sealStyle"), 0).toInt(), 0, 3));
}

struct FormulaItem {
    enum Kind { Header, Back, Action, Course, Card, Photo, Seal, EmptyNote };
    Kind kind = Header;
    QRectF rect;
    QString text;  // o la ruta de la imagen, o el id del curso
    QString sub;
    QString badge;
    QColor color;
    FormulaEntry entry;
    qreal labelHeight = 0.0;
};

// Tarjeta: 12 arriba, dibujo, 8, nombre, 9 abajo.
constexpr qreal kCardSide = 8.0, kCardTop = 12.0, kCardGap = 8.0, kCardBottom = 9.0;
constexpr qreal kTemplateArtHeight = 84.0;
constexpr double kFormulaPx = 17.0;
constexpr qreal kPageLeft = 14.0, kPageGap = 8.0;

class FormulasScrollView : public EditorScrollView {
public:
    FormulasScrollView(FormulasCache* cache, QWidget* parent)
        : EditorScrollView(parent), m_cache(cache) {}

    std::function<void(const FormulaItem&)> onTap;
    std::function<QPixmap(const FormulaEntry& entry, const QSize& logicalSize)> onRenderPreview;
    std::function<void(const FormulaEntry& entry, const QPixmap& pm, const QPoint& globalPos)> onDragStart;
    std::function<void(const QPoint& globalPos)> onDragMove;
    std::function<void(const FormulaEntry& entry, const QPoint& globalPos)> onDragEnd;

    void setItems(QVector<FormulaItem> items, qreal contentH, int slideDir) {
        m_items = std::move(items);
        m_pressedIdx = -1;
        m_dragActive = false;
        setContentHeight(contentH);
        if (slideDir != 0 && isVisible()) {
            if (!m_transAnim) {
                m_transAnim = new QVariantAnimation(this);
                m_transAnim->setDuration(tokens::motion::Slide);
                m_transAnim->setEasingCurve(tokens::motion::easeOut());
                connect(m_transAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
                    m_transX = v.toReal();
                    update();
                });
            }
            m_transAnim->stop();
            m_transAnim->setStartValue(slideDir > 0 ? 22.0 : -22.0);
            m_transAnim->setEndValue(0.0);
            m_transAnim->start();
        } else {
            if (m_transAnim)
                m_transAnim->stop();
            m_transX = 0.0;
        }
        update();
    }

    void stopAnimations() {
        if (m_transAnim)
            m_transAnim->stop();
        m_transX = 0.0;
        m_pressedIdx = -1;
        m_dragActive = false;
    }

protected:
    void paintContent(QPainter& p, const QRectF& visible) override {
        if (std::abs(m_transX) > 0.1)
            p.translate(m_transX, 0.0);

        for (int i = 0; i < m_items.size(); ++i) {
            const FormulaItem& it = m_items.at(i);
            if (!it.rect.intersects(visible))
                continue;
            const QRectF r = it.rect;
            const bool hov = (i == m_hover);
            const bool pressed = (i == m_pressedIdx);

            switch (it.kind) {
            case FormulaItem::Header: {
                p.setFont(editorFont(13.0, QFont::DemiBold));
                p.setPen(m_pal.text2);
                p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, it.text);
                break;
            }
            case FormulaItem::Back: {
                if (hov)
                    fillRound(p, r, 12.0, m_pal.hover);
                paintUiIcon(&p, QRectF(r.left() + 6.0, r.center().y() - 10.0, 20.0, 20.0), QStringLiteral("chevL"), m_pal.accentText);
                p.setFont(editorFont(17.0, QFont::DemiBold));
                p.setPen(m_pal.text);
                p.drawText(r.adjusted(32.0, 0.0, -8.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, it.text);
                break;
            }
            case FormulaItem::Action: {
                fillRound(p, r, 14.0, hov ? m_pal.fill2 : m_pal.fill1);
                paintUiIcon(&p, QRectF(r.left() + 14.0, r.center().y() - 10.0, 20.0, 20.0), it.badge, m_pal.text);
                p.setFont(editorFont(15.0, QFont::DemiBold));
                p.setPen(m_pal.text);
                p.drawText(r.adjusted(46.0, 0.0, -8.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, it.text);
                break;
            }
            case FormulaItem::Course: {
                fillRound(p, r, 16.0, m_pal.card);
                if (hov)
                    fillRound(p, r, 16.0, m_pal.hover);
                p.setFont(courseBadgeFont());
                p.setPen(m_dark ? it.color.lighter(150) : it.color);
                p.drawText(r.adjusted(14.0, 10.0, -10.0, 0.0), Qt::AlignLeft | Qt::AlignTop, it.badge);
                p.setFont(editorFont(15.0, QFont::DemiBold));
                p.setPen(m_pal.text);
                p.drawText(QRectF(r.left() + 14.0, r.top() + 38.0, r.width() - 22.0, 20.0), Qt::AlignLeft | Qt::AlignVCenter,
                           p.fontMetrics().elidedText(it.text, Qt::ElideRight, int(r.width() - 22.0)));
                p.setFont(editorFont(13.0, QFont::Normal));
                p.setPen(m_pal.text2);
                p.drawText(QRectF(r.left() + 14.0, r.top() + 58.0, r.width() - 22.0, 18.0), Qt::AlignLeft | Qt::AlignVCenter, it.sub);
                break;
            }
            case FormulaItem::Photo: {
                fillRound(p, r, 14.0, m_pal.card);
                if (hov)
                    fillRound(p, r, 14.0, m_pal.hover);
                paintArt(p, r.adjusted(7.0, 7.0, -7.0, -7.0), m_cache->get(QLatin1Char('i') + it.text, [&] {
                    QImageReader reader(it.text);
                    reader.setAutoTransform(true);
                    if (const QSize full = reader.size(); full.width() > 240 || full.height() > 240)
                        reader.setScaledSize(full.scaled(240, 240, Qt::KeepAspectRatio));
                    return QPixmap::fromImage(reader.read());
                }));
                break;
            }
            case FormulaItem::Seal: {
                if (hov)
                    fillRound(p, r, 12.0, m_pal.hover);
                paintArt(p, r.adjusted(5.0, 5.0, -5.0, -5.0),
                         m_cache->get(QStringLiteral("s%1%2").arg(m_dark ? 1 : 0).arg(it.text), [&] {
                    return renderSealThumbnail(it.text, inkOnPanel(it.color, m_pal), sealStyle(), QSize(),
                                               getThemeConfig(m_dark ? ThemeId::DarkBoard : ThemeId::PaperLight));
                }));
                break;
            }
            case FormulaItem::Card: {
                p.save();
                QRectF cr = r;
                if (pressed) {
                    p.translate(cr.center());
                    p.scale(0.97, 0.97);
                    p.translate(-cr.center());
                }
                fillRound(p, cr, 16.0, m_pal.card);
                if (hov)
                    fillRound(p, cr, 16.0, m_pal.hover);

                // Zona superior: vista previa (LaTeX real o ficha vectorial)
                const qreal labelH = it.labelHeight;
                const QRectF artBox(cr.left() + kCardSide, cr.top() + kCardTop, cr.width() - kCardSide * 2.0,
                                    cr.height() - kCardTop - kCardGap - labelH - kCardBottom);
                if (onRenderPreview && m_cache) {
                    const QString cacheKey = QStringLiteral("%1|%2|%3x%4")
                        .arg(m_dark ? 1 : 0)
                        .arg(it.entry.id)
                        .arg(int(std::lround(artBox.width())))
                        .arg(int(std::lround(artBox.height())));
                    const QPixmap* pm = m_cache->get(cacheKey, [&] {
                        return onRenderPreview(it.entry, artBox.size().toSize());
                    });
                    paintArt(p, artBox, pm);
                }

                const QRectF lblR(cr.left() + kCardSide, cr.bottom() - labelH - kCardBottom,
                                  cr.width() - kCardSide * 2.0, labelH);
                p.setFont(editorFont(13.0, QFont::Medium));
                p.setPen(m_pal.text2);
                p.drawText(lblR, Qt::AlignHCenter | Qt::AlignVCenter | Qt::TextWordWrap, it.entry.name);
                p.restore();
                break;
            }
            case FormulaItem::EmptyNote: {
                p.setFont(editorFont(15.0, QFont::Normal));
                p.setPen(m_pal.text2);
                p.drawText(r, Qt::AlignCenter | Qt::TextWordWrap, it.text);
                break;
            }
            }
        }
    }

    int itemAt(const QPointF& pos) const override {
        for (int i = int(m_items.size()) - 1; i >= 0; --i) {
            const FormulaItem& it = m_items.at(i);
            if (it.kind != FormulaItem::Header && it.kind != FormulaItem::EmptyNote && it.rect.contains(pos))
                return i;
        }
        return -1;
    }

    void itemTapped(int i) override {
        if (i < 0 || i >= m_items.size())
            return;
        onTap(FormulaItem(m_items.at(i))); // la lista puede rehacerse al tocarla
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) {
            const int idx = itemAt(e->position() + QPointF(0.0, offset()));
            m_pressedIdx = idx;
            m_pressPos = e->position();
            m_dragActive = false;
            if (idx >= 0 && m_items.at(idx).kind == FormulaItem::Card) {
                m_dragEntry = m_items.at(idx).entry;
                m_dragCandidate = true;
            } else {
                m_dragCandidate = false;
            }
            update();
        }
        EditorScrollView::mousePressEvent(e);
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        if (m_dragCandidate && (e->buttons() & Qt::LeftButton)) {
            const QPointF d = e->position() - m_pressPos;
            if (!m_dragActive && std::hypot(d.x(), d.y()) > 12.0) {
                m_dragActive = true;
                QPixmap pm;
                if (onRenderPreview)
                    pm = onRenderPreview(m_dragEntry, QSize(180, 72));
                if (onDragStart)
                    onDragStart(m_dragEntry, pm, e->globalPosition().toPoint());
            }
            if (m_dragActive) {
                if (onDragMove)
                    onDragMove(e->globalPosition().toPoint());
                e->accept();
                return;
            }
        }
        EditorScrollView::mouseMoveEvent(e);
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        const bool wasDrag = m_dragActive;
        const FormulaEntry entry = m_dragEntry;
        m_pressedIdx = -1;
        m_dragCandidate = false;
        m_dragActive = false;
        update();
        if (wasDrag) {
            if (onDragEnd)
                onDragEnd(entry, e->globalPosition().toPoint());
            e->accept();
            return;
        }
        EditorScrollView::mouseReleaseEvent(e);
    }

private:
    static void fillRound(QPainter& p, const QRectF& r, qreal radius, const QColor& c) {
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawRoundedRect(r, radius, radius);
    }
    // Centrado y sin agrandarlo.
    static void paintArt(QPainter& p, const QRectF& box, const QPixmap* pm) {
        if (!pm || pm->isNull())
            return;
        const QSizeF logical = QSizeF(pm->size()) / pm->devicePixelRatio();
        const QSizeF fit = logical.width() > box.width() || logical.height() > box.height()
            ? logical.scaled(box.size(), Qt::KeepAspectRatio) : logical;
        p.drawPixmap(QRectF(box.center() - QPointF(fit.width() * 0.5, fit.height() * 0.5), fit), *pm, QRectF(pm->rect()));
    }

    FormulasCache* m_cache = nullptr;
    QVector<FormulaItem> m_items;
    QVariantAnimation* m_transAnim = nullptr;
    qreal m_transX = 0.0;
    int m_pressedIdx = -1;
    bool m_dragCandidate = false;
    bool m_dragActive = false;
    QPointF m_pressPos;
    FormulaEntry m_dragEntry;
};

// ---------------- EditorLibraryPage ----------------

EditorLibraryPage::EditorLibraryPage(CanvasWidget* canvas, QWidget* ghostHost, QWidget* parent)
    : QWidget(parent),
      m_canvas(canvas),
      m_cache(std::make_unique<FormulasCache>()) {
    m_view = new FormulasScrollView(m_cache.get(), this);
    m_view->onTap = [this](const FormulaItem& it) {
        switch (it.kind) {
        case FormulaItem::Back: showCoursesRoot(true); break;
        case FormulaItem::Action: m_mode == Images ? emit imageRequested() : emit writeRequested(); break;
        case FormulaItem::Course: showCourse(it.entry.courseId, true); break;
        case FormulaItem::Card: insertFormulaById(it.entry.id); break;
        case FormulaItem::Photo: emit photoTapped(it.text); break;
        case FormulaItem::Seal: emit sealTapped(it.text, it.color); break;
        case FormulaItem::Header:
        case FormulaItem::EmptyNote: break;
        }
    };
    m_view->onRenderPreview = [this](const FormulaEntry& entry, const QSize& sz) { return renderCardPreview(entry, sz); };

    m_ghost = new FormulaDragGhost(ghostHost);
    const auto follow = [this](const QPoint& at) { m_ghost->moveCenterTo(m_ghost->parentWidget()->mapFromGlobal(at)); };
    m_view->onDragStart = [this, follow](const FormulaEntry&, const QPixmap& preview, const QPoint& at) {
        m_ghost->setPreview(preview, m_dark);
        follow(at);
        m_ghost->show();
        m_ghost->raise();
    };
    m_view->onDragMove = follow;
    m_view->onDragEnd = [this](const FormulaEntry& entry, const QPoint& at) { handleDragEnd(entry, at); };
}

EditorLibraryPage::~EditorLibraryPage() {
    if (m_ghost)
        m_ghost->deleteLater();
}

void EditorLibraryPage::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    m_view->applyEditorTheme(dark);
}

void EditorLibraryPage::prepareToOpen() {
    m_dropped = 0;
    m_query.clear();
    m_view->scrollTo(0.0, false);
    rebuildContent();
}

void EditorLibraryPage::refresh() {
    if (!m_courseId.isEmpty() && !libraryPackOn(QStringLiteral("for:") + m_courseId))
        m_courseId.clear();
    rebuildContent();
}

void EditorLibraryPage::setMode(Mode mode) {
    m_mode = mode;
    m_view->scrollTo(0.0, false);
    rebuildContent();
}

void EditorLibraryPage::setQuery(const QString& text) {
    if (m_query == text.trimmed())
        return;
    m_query = text.trimmed();
    m_view->scrollTo(0.0, false);
    rebuildContent();
}

void EditorLibraryPage::showCourse(const QString& courseId, bool animate) {
    m_query.clear();
    m_courseId = courseId;
    m_view->scrollTo(0.0, false);
    rebuildContent(animate ? 1 : 0);
}

void EditorLibraryPage::showCoursesRoot(bool animate) {
    m_courseId.clear();
    m_view->scrollTo(0.0, false);
    rebuildContent(animate ? -1 : 0);
}

void EditorLibraryPage::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    m_view->setGeometry(rect());
    rebuildContent();
}

void EditorLibraryPage::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    m_view->stopAnimations();
    if (m_ghost)
        m_ghost->hide();
}

void EditorLibraryPage::recordRecent(const QString& id) {
    if (id.isEmpty())
        return;
    QStringList list = readAppSetting(kRecentFormulasSetting).toStringList();
    list.removeAll(id);
    list.prepend(id);
    while (list.size() > 4)
        list.removeLast();
    writeAppSetting(kRecentFormulasSetting, list);
}

// Todas las fórmulas al mismo tamaño; solo se achica la que no cabe a lo ancho.
static double formulaPx(const FormulaEntry& entry, qreal width) {
    initMathRenderer();
    const double natural = measureLatexFormula(entry.latex, kFormulaPx, false).width();
    return natural > width - 6.0 ? std::max(10.0, kFormulaPx * (width - 6.0) / natural) : kFormulaPx;
}

static QSizeF formulaSize(const FormulaEntry& entry, qreal width) {
    return measureLatexFormula(entry.latex, formulaPx(entry, width), false);
}

void EditorLibraryPage::rebuildContent(int slideDir) {
    QVector<FormulaItem> items;
    const qreal left = kPageLeft, gap = kPageGap;
    const qreal innerW = std::max<qreal>(120.0, width() - 2.0 * left);
    const qreal colW = (innerW - gap) * 0.5;
    qreal y = 4.0;

    const auto add = [&](FormulaItem::Kind kind, const QRectF& rect, const QString& text) -> FormulaItem& {
        FormulaItem it;
        it.kind = kind;
        it.rect = rect;
        it.text = text;
        items.append(it);
        return items.last();
    };
    const auto addHeader = [&](const QString& text) {
        add(FormulaItem::Header, QRectF(left + 6.0, y + 12.0, innerW - 12.0, 18.0), text);
        y += 38.0;
    };
    const auto addAction = [&](const QString& icon, const QString& text) {
        add(FormulaItem::Action, QRectF(left, y, innerW, 46.0), text).badge = icon;
        y += 50.0;
    };

    const QFontMetricsF nameMetrics(editorFont(13.0, QFont::Medium));
    auto makeCard = [&](const FormulaEntry& e) {
        const qreal cardW = e.wide ? innerW : colW;
        const qreal textW = cardW - kCardSide * 2.0;
        FormulaItem c;
        c.kind = FormulaItem::Card;
        c.entry = e;
        c.labelHeight = std::ceil(nameMetrics.boundingRect(QRectF(0, 0, textW, 200), Qt::TextWordWrap, e.name).height());
        const qreal artH = e.templateId.isEmpty() ? formulaSize(e, textW).height() : kTemplateArtHeight;
        c.rect = QRectF(0, 0, cardW, std::max(e.wide ? 86.0 : 98.0,
            std::ceil(artH) + c.labelHeight + kCardTop + kCardGap + kCardBottom));
        return c;
    };
    // Dos columnas; las dos tarjetas de una fila miden lo mismo.
    auto addGrid = [&](const QVector<FormulaEntry>& entries) {
        for (int i = 0; i < entries.size();) {
            FormulaItem a = makeCard(entries.at(i++));
            a.rect.moveTo(left, y);
            if (!a.entry.wide && i < entries.size() && !entries.at(i).wide) {
                FormulaItem b = makeCard(entries.at(i++));
                b.rect.moveTo(left + colW + gap, y);
                const qreal h = std::max(a.rect.height(), b.rect.height());
                a.rect.setHeight(h);
                b.rect.setHeight(h);
                items.append(b);
            }
            items.append(a);
            y = a.rect.bottom() + (i < entries.size() ? gap : 0.0);
        }
    };

    if (!m_query.isEmpty()) {
        for (const auto& [course, list] : searchFormulaEntries(m_query)) {
            if (!libraryPackOn(QStringLiteral("for:") + course.id))
                continue;
            addHeader(course.name);
            addGrid(list);
        }
        const QString key = editorSearchKey(m_query);
        qreal x = left;
        bool any = false;
        for (const SealPreset& seal : sealPresets()) {
            if (!editorSearchKey(seal.text).contains(key) || !libraryPackOn(QStringLiteral("sel:") + seal.category))
                continue;
            if (!std::exchange(any, true))
                addHeader(tr("Sellos"));
            const QSizeF art = sealThumbnailSize(seal.text, sealStyle());
            const qreal w = std::min(innerW, art.width() * 35.0 / std::max(1.0, art.height()) + 10.0);
            if (x > left && x + w > left + innerW) {
                x = left;
                y += 49.0;
            }
            add(FormulaItem::Seal, QRectF(x, y, w, 45.0), seal.text).color = seal.color;
            x += w + 4.0;
        }
        if (any)
            y += 45.0;
        QVector<FormulaEntry> drawings;
        for (const auto& pack : drawingPacks())
            for (const FormulaEntry& e : pack.second)
                if (formulaMatches(e, m_query) && libraryPackOn(QStringLiteral("img:") + pack.first))
                    drawings.append(e);
        if (!drawings.isEmpty()) {
            addHeader(tr("Imágenes"));
            addGrid(drawings);
        }
        if (items.isEmpty()) {
            add(FormulaItem::EmptyNote, QRectF(left + 12.0, 44.0, innerW - 24.0, 48.0), tr("No hay nada con ese nombre."));
            y = 110.0;
        }
    } else if (m_mode == Images) {
        addAction(QStringLiteral("plus"), tr("Traer de la computadora"));
        QStringList mine;
        for (const QString& path : readAppSetting(kRecentImagesSetting).toStringList())
            if (QFileInfo::exists(path))
                mine.append(path);
        if (!mine.isEmpty()) {
            addHeader(tr("Tuyas"));
            const qreal cell = (innerW - 2.0 * gap) / 3.0;
            for (int i = 0; i < mine.size(); ++i)
                add(FormulaItem::Photo, QRectF(left + (i % 3) * (cell + gap), y + (i / 3) * (cell + gap), cell, cell), mine.at(i));
            y += (mine.size() + 2) / 3 * (cell + gap) - gap;
        }
        for (const auto& [name, list] : drawingPacks()) {
            if (!libraryPackOn(QStringLiteral("img:") + name))
                continue;
            addHeader(name);
            addGrid(list);
        }
    } else if (!m_courseId.isEmpty()) {
        const auto& courses = allFormulaCourses();
        const auto course = std::find_if(courses.cbegin(), courses.cend(), [this](const FormulaCourse& c) { return c.id == m_courseId; });
        add(FormulaItem::Back, QRectF(left - 6.0, y, innerW + 12.0, 42.0), course == courses.cend() ? QString() : course->name);
        y += 40.0;
        for (const auto& [topic, list] : formulaTopicsForCourse(m_courseId)) {
            addHeader(topic);
            addGrid(list);
        }
    } else {
        addAction(QStringLiteral("pen"), tr("Escribir una fórmula"));
        QVector<FormulaEntry> recents;
        for (const QString& id : readAppSetting(kRecentFormulasSetting).toStringList())
            if (const auto found = findFormulaEntry(id); found && !found->courseId.isEmpty())
                recents.append(*found);
        if (!recents.isEmpty()) {
            addHeader(tr("Usadas hace poco"));
            addGrid(recents);
        }
        addHeader(tr("Cursos"));
        int n = 0;
        for (const FormulaCourse& course : allFormulaCourses()) {
            if (!libraryPackOn(QStringLiteral("for:") + course.id))
                continue;
            FormulaItem& it = add(FormulaItem::Course, QRectF(left + (n % 2) * (colW + gap), y + (n / 2) * 96.0, colW, 88.0), course.name);
            it.badge = course.badge;
            it.color = course.color;
            it.sub = tr("%1 fórmulas").arg(formulaCountForCourse(course.id));
            it.entry.courseId = course.id;
            ++n;
        }
        y += (n + 1) / 2 * 96.0 - 8.0;
    }

    m_view->setItems(std::move(items), y + 14.0, slideDir);
}

QPixmap EditorLibraryPage::renderCardPreview(const FormulaEntry& entry, const QSize& logicalSize) const {
    const int lw = std::max(32, logicalSize.width());
    const int lh = std::max(24, logicalSize.height());
    constexpr qreal kDpr = 2.0;

    if (!entry.templateId.isEmpty()) {
        const auto tpl = findStickerTemplate(entry.templateId);
        if (!tpl)
            return {};
        const ThemeConfig theme = getThemeConfig(m_dark ? ThemeId::DarkBoard : ThemeId::PaperLight);
        QPixmap pm = renderStickerThumbnail(*tpl, QSize(int(lw * kDpr), int(lh * kDpr)),
                                            theme, StickerStyle::DiagramOnly); // su nombre va debajo
        pm.setDevicePixelRatio(kDpr);
        return pm;
    }

    initMathRenderer();
    const QSizeF finalSz = formulaSize(entry, lw);
    if (finalSz.isEmpty())
        return {};

    const int pw = std::max(2, int(std::ceil((finalSz.width() + 6.0) * kDpr)));
    const int ph = std::max(2, int(std::ceil((finalSz.height() + 6.0) * kDpr)));
    QPixmap pm(pw, ph);
    pm.setDevicePixelRatio(kDpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    drawLatexFormula(p, QPointF(3.0, 3.0), entry.latex, formulaPx(entry, lw), m_pal.text, false);
    return pm;
}

bool EditorLibraryPage::insertFormulaById(const QString& id, const QPointF* screenDrop) {
    if (!m_canvas)
        return false;
    const auto found = findFormulaEntry(id);
    if (!found)
        return false;

    QPointF dropPt;
    const QPointF* usePt = screenDrop;
    if (!usePt && m_dropPoint) {
        dropPt = m_dropPoint(m_dropped);
        usePt = &dropPt;
    }

    bool ok = false;
    if (!found->templateId.isEmpty()) {
        ok = m_canvas->insertStickerTemplate(found->templateId, StickerStyle::CleanWithTitle, usePt);
    } else if (!found->latex.isEmpty()) {
        ok = m_canvas->insertLatexFormula(found->latex, usePt);
    }
    if (ok) {
        ++m_dropped;
        if (!found->courseId.isEmpty())
            recordRecent(found->id);
        if (m_mode == Formulas && m_courseId.isEmpty() && m_query.isEmpty())
            rebuildContent();
    }
    return ok;
}

void EditorLibraryPage::handleDragEnd(const FormulaEntry& entry, const QPoint& globalPos) {
    m_ghost->hide();
    // Soltarla sobre el propio panel es arrepentirse.
    const QWidget* panel = parentWidget();
    if (!m_canvas || panel->rect().contains(panel->mapFromGlobal(globalPos)))
        return;
    const QPointF inCanvas = m_canvas->mapFromGlobal(globalPos);
    if (m_canvas->rect().contains(inCanvas.toPoint()))
        insertFormulaById(entry.id, &inCanvas);
}

} // namespace finily
