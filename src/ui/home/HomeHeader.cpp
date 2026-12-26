#include "ui/home/HomeHeader.h"

#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"
#include "ui/home/SheetWidgets.h"

#include <QApplication>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QToolButton>
#include <QWindow>

#include <algorithm>

namespace finily {
namespace {

QFont headFont(qreal px, QFont::Weight weight) {
    QFont f = QApplication::font();
    f.setPixelSize(qRound(px));
    f.setWeight(weight);
    return f;
}

constexpr int kSearchTop = 6, kSearchH = 44, kFilterH = 44, kPillPadX = 5, kPillPadTop = 6, kPillPadBot = 10;

} // namespace

// Botón redondo de 42 px con un icono.
class HeaderIconButton : public QWidget {
    Q_OBJECT

public:
    HeaderIconButton(QString icon, const QString& tip, QWidget* parent = nullptr)
        : QWidget(parent)
        , m_icon(std::move(icon)) {
        setFixedSize(42, 42);
        setToolTip(tip);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
    }

    void setDark(bool dark) {
        m_dark = dark;
        update();
    }
    void setBadge(bool on) {
        m_badge = on;
        update();
    }

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const SheetColors c = sheetColors(m_dark);
        p.setPen(Qt::NoPen);
        p.setBrush(underMouse() ? c.fill2 : c.fill);
        p.drawEllipse(QRectF(rect()));
        paintUiIcon(&p, QRectF(11, 11, 20, 20), m_icon, c.text);
        if (m_badge) {
            p.setPen(QPen(tokens::paletteFor(m_dark).bg, 2.0));
            p.setBrush(c.accent);
            p.drawEllipse(QPointF(35, 7), 5, 5);
        }
    }

    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && rect().contains(event->pos()))
            emit clicked();
    }

private:
    QString m_icon;
    bool m_badge = false;
    bool m_dark = false;
};

// Píldora con texto e icono opcional: normal, de acento («Nuevo», «Listo») o roja («Vaciar»).
class HeaderPillButton : public QWidget {
    Q_OBJECT

public:
    enum Look { Surface, Plain, Accent, Danger };

    HeaderPillButton(const QString& text, const QString& icon, Look look, QWidget* parent = nullptr, int height = 44)
        : QWidget(parent)
        , m_icon(icon)
        , m_look(look)
        , m_pillH(height) {
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setFixedHeight(m_pillH + kPillPadTop + kPillPadBot);
        setText(text);
    }

    void setText(const QString& text) {
        m_text = text;
        const bool small = m_pillH < 40;
        m_font = headFont(14, QFont::DemiBold);
        int pillW = m_pillH;
        if (!m_text.isEmpty()) {
            const int pad = small ? 14 : 18;
            pillW = 2 * pad + (m_icon.isEmpty() ? 0 : iconSize() + 8) + QFontMetrics(m_font).horizontalAdvance(text);
        }
        setFixedWidth(pillW + 2 * kPillPadX);
        update();
    }

    void setDark(bool dark) {
        m_dark = dark;
        update();
    }

    QRectF pillRect() const { return QRectF(kPillPadX, kPillPadTop, width() - 2 * kPillPadX, m_pillH); }

signals:
    void clicked();

protected:
    int iconSize() const { return m_pillH < 40 ? 15 : 18; }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const SheetColors c = sheetColors(m_dark);
        const QColor fg = m_look == Accent   ? c.accentFg
                        : m_look == Danger ? c.danger
                                           : c.text;
        const QRectF pr = pillRect();
        const QRectF box = pr.adjusted(0.5, 0.5, -0.5, -0.5);
        const qreal r = m_pillH / 2.0;
        if (m_look == Surface || m_look == Danger) {
            p.setPen(QPen(c.edge, 0.75));
            p.setBrush(underMouse() ? (m_dark ? QColor(0x28, 0x28, 0x2C) : QColor(0xF6, 0xF6, 0xF9)) : c.menu);
            p.drawRoundedRect(box, r, r);
        } else {
            p.setPen(Qt::NoPen);
            p.setBrush(m_look == Accent ? (underMouse() ? homePaletteFor(m_dark).accentHover : c.accent)
                                        : (underMouse() ? c.fill2 : c.fill));
            p.drawRoundedRect(pr, r, r);
        }
        if (m_text.isEmpty() && !m_icon.isEmpty()) {
            const qreal s = 22.0;
            paintUiIcon(&p, QRectF(pr.center().x() - s / 2.0, pr.center().y() - s / 2.0, s, s), m_icon, fg);
            return;
        }
        qreal x = pr.left() + (m_pillH < 40 ? 14 : 18);
        if (!m_icon.isEmpty()) {
            paintUiIcon(&p, QRectF(x, pr.center().y() - iconSize() / 2.0, iconSize(), iconSize()), m_icon, fg);
            x += iconSize() + 8;
        }
        p.setFont(m_font);
        p.setPen(fg);
        p.drawText(QRectF(x, pr.top(), pr.right() - x, pr.height()), Qt::AlignLeft | Qt::AlignVCenter, m_text);
    }

    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && pillRect().adjusted(-2, -2, 2, 2).contains(event->position()))
            emit clicked();
    }

private:
    QString m_text, m_icon;
    QFont m_font;
    Look m_look;
    int m_pillH = 44;
    bool m_dark = false;
};

// Título pequeño de la barra, visible según lo que se haya desplazado la página.
class HeaderTitle : public QWidget {
public:
    using QWidget::QWidget;
    void setText(const QString& text) {
        m_text = text;
        update();
    }
    void setShown(qreal amount) {
        if (!qFuzzyCompare(amount + 1.0, m_shown + 1.0)) {
            m_shown = amount;
            update();
        }
    }
    QColor ink;

protected:
    void paintEvent(QPaintEvent*) override {
        if (m_shown <= 0.01)
            return;
        QPainter p(this);
        p.setOpacity(m_shown);
        QFont f = headFont(32, QFont::DemiBold);
        f.setLetterSpacing(QFont::AbsoluteSpacing, -0.96);
        p.setFont(f);
        p.setPen(ink);
        p.drawText(rect().translated(0, -3), Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetrics(f).elidedText(m_text, Qt::ElideRight, width()));
    }

private:
    QString m_text;
    qreal m_shown = 1.0;
};

// Ficha de ámbito (.sfield .scope): «[carpeta] Apuntes ×».
class SearchScopeChip : public QWidget {
    Q_OBJECT

public:
    explicit SearchScopeChip(QWidget* parent = nullptr)
        : QWidget(parent) {
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(26);
        setToolTip(QStringLiteral("Buscar en toda la biblioteca"));
        hide();
    }

    void setName(const QString& name) {
        m_name = name;
        const QFont f = chipFont();
        setFixedWidth(9 + 13 + 6 + QFontMetrics(f).horizontalAdvance(name) + 6 + 13 + 7);
        setVisible(!name.isEmpty());
        update();
    }

    bool hasScope() const { return !m_name.isEmpty(); }
    HomePalette pal = homePaletteFor(false);
    bool dark = false;

signals:
    void cleared();

protected:
    QFont chipFont() const {
        QFont f = font();
        f.setPixelSize(13);
        f.setWeight(QFont::DemiBold);
        return f;
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const tokens::Palette tk = tokens::paletteFor(dark);
        p.setPen(Qt::NoPen);
        p.setBrush(tk.soft);
        p.drawRoundedRect(QRectF(rect()), 8, 8);
        paintUiIcon(&p, QRectF(9, 6.5, 13, 13), QStringLiteral("folder"), tk.icon);
        p.setFont(chipFont());
        p.setPen(tk.icon);
        p.drawText(QRect(28, 0, width() - 28 - 20, height()), Qt::AlignLeft | Qt::AlignVCenter, m_name);
        paintUiIcon(&p, QRectF(width() - 20, 6.5, 13, 13), QStringLiteral("x"), tk.faint);
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()))
            emit cleared();
    }

private:
    QString m_name;
};

// ---------------------------------------------------------------- título, buscador y filtros
LibraryTop::LibraryTop(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    m_scope = new SearchScopeChip(this);
    m_edit = new QLineEdit(this);
    m_edit->setObjectName(QStringLiteral("finilySearch"));
    m_edit->setPlaceholderText(QStringLiteral("Buscar"));
    m_edit->setFrame(false);
    m_edit->installEventFilter(this);
    connect(m_edit, &QLineEdit::textChanged, this, qOverload<>(&QWidget::update));

    m_kinds = new SegControl({QStringLiteral("Todo"), QStringLiteral("Pizarras"), QStringLiteral("Cuadernos"),
                              QStringLiteral("PDF")}, this);
    connect(m_kinds, &SegControl::picked, this, &LibraryTop::kindPicked); // mismo orden que LibraryFilter::Kind
    m_sort = new HeaderPillButton(QString(), QStringLiteral("sort"), HeaderPillButton::Surface, this,
                                  kFilterH);
    m_sort->setToolTip(QStringLiteral("Cambiar el orden"));
    connect(m_sort, &HeaderPillButton::clicked, this, [this] {
        emit sortRequested(m_sort->mapToGlobal(QPoint(m_sort->width(), m_sort->height() + 6)));
    });
}

void LibraryTop::setTitle(const QString& title, const QColor& dot) {
    m_title = title;
    m_dot = dot;
    update();
}

void LibraryTop::setFiltersVisible(bool visible) {
    m_filters = visible;
    m_kinds->hide();
}

void LibraryTop::setSortVisible(bool visible) {
    m_sort->setVisible(visible);
    relayout();
    update();
}

void LibraryTop::setSearchVisible(bool visible) {
    m_searchOn = visible;
    m_edit->setVisible(visible);
    if (!visible)
        m_scope->hide();
    update();
}

void LibraryTop::setFilter(int kind, const QString& sortLabel) {
    m_kinds->setCurrent(kind);
    m_sort->setToolTip(QStringLiteral("Ordenar · %1").arg(sortLabel));
    relayout();
}

void LibraryTop::setScope(const QString& name) {
    m_scope->setName(name);
    relayout();
}

void LibraryTop::applyTheme(const HomePalette& pal, bool dark) {
    m_dark = dark;
    m_kinds->setUnder(pal.bg);
    m_kinds->setDark(dark);
    m_sort->setDark(dark);
    m_scope->pal = pal;
    m_scope->dark = dark;
    m_scope->update();
    update();
}

int LibraryTop::contentHeight() const {
    return kSearchH;
}

QRect LibraryTop::searchRect() const {
    return QRect(kPillPadX, kSearchTop, std::max(0, width() - (m_sort->isHidden() ? 5 : m_sort->width() + 5) - kPillPadX), kSearchH);
}

QRect LibraryTop::clearRect() const {
    return QRect(searchRect().right() - 39, kSearchTop, 40, kSearchH);
}

void LibraryTop::relayout() {
    const QRect sr = searchRect();
    const bool scoped = m_scope->hasScope();
    m_scope->move(sr.left() + 45, kSearchTop + (kSearchH - m_scope->height()) / 2);
    const int left = scoped ? m_scope->geometry().right() + 10 : sr.left() + 45;
    m_edit->setGeometry(left, kSearchTop, std::max(60, sr.right() - left - 36), kSearchH);
    m_sort->move(width() - m_sort->width(), 0);
    m_kinds->hide();
}

void LibraryTop::resizeEvent(QResizeEvent*) {
    relayout();
}

void LibraryTop::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const SheetColors c = sheetColors(m_dark);
    if (!m_searchOn)
        return;
    const QRectF sr = QRectF(searchRect());
    const bool focused = m_edit && m_edit->hasFocus();
    p.setBrush(c.menu);
    p.setPen(focused ? QPen(kMarkBlue, 2.0) : QPen(c.edge, 0.75));
    p.drawRoundedRect(sr.adjusted(focused ? 1.0 : 0.5, focused ? 1.0 : 0.5,
                                  focused ? -1.0 : -0.5, focused ? -1.0 : -0.5), 22, 22);
    paintUiIcon(&p, QRectF(sr.left() + 18, kSearchTop + 12.5, 19, 19), QStringLiteral("search"), c.text2);
    if (!m_edit->text().isEmpty())
        paintUiIcon(&p, QRectF(clearRect()).adjusted(12, 14, -12, -14), QStringLiteral("x"), c.text2);
}

void LibraryTop::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && m_searchOn) {
        if (!m_edit->text().isEmpty() && clearRect().contains(event->pos())) {
            m_edit->clear();
            return;
        }
        if (searchRect().contains(event->pos())) {
            m_edit->setFocus(Qt::MouseFocusReason);
            return;
        }
    }
    QWidget::mousePressEvent(event); // el resto es espacio vacío de la rejilla
}

void LibraryTop::mouseMoveEvent(QMouseEvent* event) {
    const bool clear = m_searchOn && !m_edit->text().isEmpty() && clearRect().contains(event->pos());
    setCursor(clear ? Qt::PointingHandCursor : (m_searchOn && searchRect().contains(event->pos()) ? Qt::IBeamCursor
                                                                                                 : Qt::ArrowCursor));
}

bool LibraryTop::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_edit && (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut))
        update();
    if (watched == m_edit && event->type() == QEvent::KeyPress
        && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
        m_edit->clear();
        m_edit->clearFocus();
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

// ---------------------------------------------------------------- barra fija
HomeHeader::HomeHeader(QWidget* parent)
    : QWidget(parent) {
    setAttribute(Qt::WA_StyledBackground, false);
    setFixedHeight(83);

    m_top = new LibraryTop(this);
    connect(m_top->edit(), &QLineEdit::textChanged, this, &HomeHeader::searchTextChanged);
    connect(m_top->edit(), &QLineEdit::returnPressed, this, &HomeHeader::searchSubmitted);
    connect(m_top->scope(), &SearchScopeChip::cleared, this, [this] {
        emit searchScopeCleared();
        m_top->edit()->setFocus(Qt::OtherFocusReason);
    });

    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(20, 13, 27, 6);
    row->setSpacing(0);

    m_crumbBox = new QWidget(this);
    m_crumbRow = new QHBoxLayout(m_crumbBox);
    m_crumbRow->setContentsMargins(0, 0, 10, 0);
    m_crumbRow->setSpacing(4);
    m_crumbBox->hide();
    row->addWidget(m_crumbBox);

    m_smallTitle = new HeaderTitle(this);
    m_smallTitle->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    row->addWidget(m_smallTitle, 1);
    m_top->setMinimumWidth(196);
    m_top->setMaximumWidth(314);
    m_top->setFixedHeight(kSearchH + kPillPadTop + kPillPadBot);
    row->addWidget(m_top, 1);

    const auto pill = [&](const QString& text, const QString& icon, HeaderPillButton::Look look, auto signal) {
        auto* b = new HeaderPillButton(text, icon, look, this);
        connect(b, &HeaderPillButton::clicked, this, signal);
        row->addWidget(b);
        return b;
    };
    m_emptyTrashBtn = pill(QStringLiteral("Vaciar"), {}, HeaderPillButton::Danger, &HomeHeader::emptyTrashRequested);
    m_filterBtn = new HeaderIconButton(QStringLiteral("filter"), QStringLiteral("Más filtros"), this);
    connect(m_filterBtn, &HeaderIconButton::clicked, this, &HomeHeader::filterRequested);
    row->addWidget(m_filterBtn);
    m_editTagBtn = pill(QStringLiteral("Editar"), {}, HeaderPillButton::Surface, &HomeHeader::editTagRequested);
    m_selectBtn = pill(QStringLiteral("Seleccionar"), {}, HeaderPillButton::Surface, &HomeHeader::selectRequested);
    m_selectBtn->hide();
    m_newBtn = pill(QStringLiteral("Nuevo"), QStringLiteral("plus"), HeaderPillButton::Accent, &HomeHeader::newRequested);
    m_allBtn = pill(QStringLiteral("Todas"), {}, HeaderPillButton::Surface, &HomeHeader::selectAllRequested);
    m_doneBtn = pill(QStringLiteral("Listo"), {}, HeaderPillButton::Accent, &HomeHeader::selectDoneRequested);

#ifdef Q_OS_WIN
    auto makeWinBtn = [this](int kind, const QString& tip) {
        auto* btn = new QToolButton(this);
        btn->setFixedSize(30, 30);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setToolTip(tip);
        btn->setAttribute(Qt::WA_Hover, true);
        btn->setProperty("winKind", kind);
        btn->setStyleSheet(QStringLiteral(
            "QToolButton { border: none; border-radius: 8px; background: transparent; }"
            "QToolButton:hover { background: %1; }")
            .arg(kind == 2 ? QStringLiteral("rgba(220,38,38,220)") : QStringLiteral("rgba(128,128,128,45)")));
        btn->installEventFilter(this);
        connect(btn, &QToolButton::clicked, this, [this, kind] {
            QWidget* w = window();
            if (!w)
                return;
            if (kind == 0)
                w->showMinimized();
            else if (kind == 1) {
                if (w->isMaximized())
                    w->showNormal();
                else
                    w->showMaximized();
            } else {
                w->close();
            }
        });
        return btn;
    };
    row->addSpacing(6);
    row->addWidget(makeWinBtn(0, QStringLiteral("Minimizar")));
    row->addWidget(makeWinBtn(1, QStringLiteral("Maximizar / Restaurar")));
    row->addWidget(makeWinBtn(2, QStringLiteral("Cerrar")));
#endif

    setSectionTitle(QStringLiteral("Documentos"));
    setActions(false, false, true, false);
}

void HomeHeader::rebuildCrumbs(const QStringList& ancestors) {
    const QString key = ancestors.join(QLatin1Char('/')) + QString::number(ancestors.size());
    if (key == m_crumbKey)
        return;
    m_crumbKey = key;
    while (QLayoutItem* item = m_crumbRow->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    QString target;
    for (int i = 0; i < ancestors.size(); ++i) {
        auto* mark = new QLabel(m_crumbBox); // ‹ delante de la primera, › entre niveles
        mark->setPixmap(uiIcon(i == 0 ? QStringLiteral("chevL") : QStringLiteral("chevR"),
                               i == 0 ? m_pal.accent : m_pal.faint, 16).pixmap(16, 16));
        m_crumbRow->addWidget(mark);
        if (i > 0)
            target = target.isEmpty() ? ancestors.at(i) : target + QLatin1Char('/') + ancestors.at(i);
        auto* btn = new QToolButton(m_crumbBox);
        btn->setObjectName(QStringLiteral("finilyCrumbBtn"));
        btn->setText(QFontMetrics(headFont(16, QFont::Medium)).elidedText(ancestors.at(i), Qt::ElideRight, 160));
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFocusPolicy(Qt::NoFocus);
        connect(btn, &QToolButton::clicked, this, [this, target] { emit breadcrumbClicked(target); });
        m_crumbRow->addWidget(btn);
    }
    m_crumbBox->setVisible(!ancestors.isEmpty());
}

void HomeHeader::setSectionTitle(const QString& title) {
    rebuildCrumbs({});
    m_smallTitle->setText(title);
    m_top->setTitle(title);
}

void HomeHeader::setFolderBreadcrumb(const QString& relativePath) {
    QStringList parts = relativePath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    const QString name = parts.isEmpty() ? QString() : parts.takeLast();
    rebuildCrumbs(QStringList{QStringLiteral("Carpetas")} + parts);
    m_smallTitle->setText(name);
    m_top->setTitle(name);
}

void HomeHeader::setTagTitle(const QString& tagName, const QColor& color) {
    rebuildCrumbs({});
    m_smallTitle->setText(tagName);
    m_top->setTitle(tagName, color);
}

void HomeHeader::setActions(bool trash, bool tag, bool hasItems, bool selecting) {
    m_editTagBtn->setVisible(tag && !selecting);
    m_emptyTrashBtn->setVisible(trash && hasItems && !selecting);
    m_filterBtn->hide();
    m_selectBtn->hide();
    m_newBtn->setVisible(!trash && !selecting);
    m_allBtn->setVisible(selecting);
    m_doneBtn->setVisible(selecting);
}

void HomeHeader::setScroll(int y) {
    Q_UNUSED(y);
}

QString HomeHeader::searchText() const {
    return m_top->edit()->text();
}

QRect HomeHeader::newButtonGeometry() const {
    return m_newBtn->geometry();
}

QRect HomeHeader::filterButtonGeometry() const {
    return m_filterBtn->geometry();
}

void HomeHeader::setFilterActive(bool active) {
    m_filterBtn->setBadge(active);
}

void HomeHeader::setSearchScope(const QString& name) {
    m_top->setScope(name);
}

void HomeHeader::openSearch() {
    m_top->edit()->setFocus(Qt::ShortcutFocusReason);
    m_top->edit()->selectAll();
}

void HomeHeader::closeSearch() {
    m_top->edit()->clear();
    m_top->edit()->clearFocus();
}

bool HomeHeader::eventFilter(QObject* watched, QEvent* event) {
#ifdef Q_OS_WIN
    if (event->type() == QEvent::Paint && watched && watched->property("winKind").isValid()) {
        auto* btn = qobject_cast<QWidget*>(watched);
        if (btn) {
            const bool result = QWidget::eventFilter(watched, event);
            QPainter p(btn);
            p.setRenderHint(QPainter::Antialiasing, true);
            const int kind = watched->property("winKind").toInt();
            const bool hovered = btn->underMouse();
            const QColor fg = (kind == 2 && hovered) ? QColor(Qt::white) : m_pal.text;
            p.setPen(QPen(fg, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            const QPointF c = QRectF(btn->rect()).center();
            if (kind == 0) {
                p.drawLine(QPointF(c.x() - 5.0, c.y() + 1.0), QPointF(c.x() + 5.0, c.y() + 1.0));
            } else if (kind == 1) {
                const bool maxed = window() && window()->isMaximized();
                if (maxed) {
                    p.drawRect(QRectF(c.x() - 4.5, c.y() - 2.5, 7.0, 7.0));
                    p.drawLine(QPointF(c.x() - 2.0, c.y() - 4.5), QPointF(c.x() + 4.5, c.y() - 4.5));
                    p.drawLine(QPointF(c.x() + 4.5, c.y() - 4.5), QPointF(c.x() + 4.5, c.y() + 2.0));
                } else {
                    p.drawRoundedRect(QRectF(c.x() - 4.5, c.y() - 4.5, 9.0, 9.0), 1.5, 1.5);
                }
            } else {
                p.drawLine(QPointF(c.x() - 4.2, c.y() - 4.2), QPointF(c.x() + 4.2, c.y() + 4.2));
                p.drawLine(QPointF(c.x() + 4.2, c.y() - 4.2), QPointF(c.x() - 4.2, c.y() + 4.2));
            }
            return result;
        }
    }
#endif
    return QWidget::eventFilter(watched, event);
}

void HomeHeader::applyTheme(const HomePalette& pal, bool dark) {
    m_pal = pal;
    m_dark = dark;
    m_filterBtn->setDark(dark);
    for (HeaderPillButton* b : {m_emptyTrashBtn, m_editTagBtn, m_selectBtn, m_newBtn, m_allBtn, m_doneBtn})
        b->setDark(dark);
    m_smallTitle->ink = pal.text;
    m_smallTitle->update();
    m_top->applyTheme(pal, dark);
}

void HomeHeader::mousePressEvent(QMouseEvent* event) {
#ifdef Q_OS_WIN
    if (event->button() == Qt::LeftButton && !childAt(event->pos())) {
        if (QWidget* w = window()) {
            if (QWindow* wh = w->windowHandle()) {
                wh->startSystemMove();
                return;
            }
        }
    }
#endif
    QWidget::mousePressEvent(event);
}

void HomeHeader::mouseDoubleClickEvent(QMouseEvent* event) {
#ifdef Q_OS_WIN
    if (event->button() == Qt::LeftButton && !childAt(event->pos())) {
        if (QWidget* w = window()) {
            if (w->isMaximized())
                w->showNormal();
            else
                w->showMaximized();
            return;
        }
    }
#endif
    QWidget::mouseDoubleClickEvent(event);
}

} // namespace finily

#include "HomeHeader.moc"
