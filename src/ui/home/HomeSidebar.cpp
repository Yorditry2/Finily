#include "ui/home/HomeSidebar.h"

#include "core/Utils.h"
#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"
#include "ui/home/UpdateBanner.h"

#include <QVariantAnimation>
#include <QContextMenuEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {

QString sidebarFolderIcon(int index) {
    static const char* const kNames[] = {"", "book", "shape", "sun", "star", "music", "flask",
                                         "code", "calc", "globe", "heart", "case", "pencil", "bolt"};
    return QString::fromLatin1(kNames[std::clamp(index, 0, 13)]);
}

// En el PC la barra es callada: iconos grises, sin cifras y solo lo que se usa. La tableta va aparte.
bool calm() { return !tabletUi(); }

} // namespace

// Fila de navegación: icono, o color de carpeta / etiqueta, con su cuenta a la derecha.
class SidebarNavRow : public QWidget {
    Q_OBJECT

public:
    SidebarNavRow(QString icon, QString label, QWidget* parent = nullptr)
        : QWidget(parent)
        , m_icon(std::move(icon))
        , m_label(std::move(label)) {
        setFixedHeight(calm() ? 40 : 43);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_Hover, true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    // Carpeta: cuadrito redondeado y sangría por nivel.
    void makeTreeItem(const FolderMeta& meta) {
        m_meta = meta;
        m_isFolder = true;
        setProperty("longPressMenu", true);
        m_dot = tokens::folderColor(meta.colorIndex).body2;
        m_count = meta.documentCount;
    }

    // Etiqueta: punto de color.
    void makeTagItem(const TagInfo& tag) {
        m_tag = tag;
        m_isTag = true;
        setProperty("longPressMenu", true);
        m_dot = tokens::folderColor(tag.colorIndex).body2;
    }

    const FolderMeta& meta() const { return m_meta; }
    const TagInfo& tag() const { return m_tag; }

    // Más tenue que las demás: se usa poco.
    void setFaded(bool faded) { m_faded = faded; }
    void setCount(int n) {
        m_count = n;
        update();
    }
    void setActive(bool active) {
        m_active = active;
        update();
    }
    void setDropHighlight(bool on) {
        if (m_drop != on) {
            m_drop = on;
            if (m_icon == QLatin1String("trash"))
                setLidOpen(on);
            update();
        }
    }
    // La tapa de la papelera se abre al acercarle algo.
    void setLidOpen(bool open) {
        if (!m_lidAnim) {
            m_lidAnim = new QVariantAnimation(this);
            m_lidAnim->setDuration(tokens::motion::Slide);
            m_lidAnim->setEasingCurve(tokens::motion::easeOut());
            connect(m_lidAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
                m_lid = v.toReal();
                update();
            });
        }
        m_lidAnim->stop();
        m_lidAnim->setStartValue(m_lid);
        m_lidAnim->setEndValue(open ? 1.0 : 0.0);
        m_lidAnim->start();
    }
    QPoint iconCenter() const { return QPoint(26, height() / 2); }
    void setDark(bool dark) {
        m_dark = dark;
        update();
    }

signals:
    void clicked();
    void menuRequested(const finily::FolderMeta& meta, const QPoint& globalPos);
    void tagMenuRequested(const finily::TagInfo& tag, const QPoint& globalPos);

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const SheetColors c = sheetColors(m_dark);
        const QColor dropBg = c.accent;
        const QRectF pill = QRectF(rect()).adjusted(4.0, 0.0, -4.0, -1.0);
        if (m_drop) {
            p.setPen(Qt::NoPen);
            p.setBrush(dropBg);
            p.drawRoundedRect(pill, 13, 13);
        } else if (m_active) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.fill2);
            p.drawRoundedRect(pill, 13, 13);
        } else if (underMouse()) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.fill);
            p.drawRoundedRect(pill, 13, 13);
        }

        const QColor icon = m_drop ? QColor(Qt::white) : !calm() ? c.text : m_active ? c.accent : c.text2;
        int x = 16 + (m_isFolder ? std::min(m_meta.depth, 5) * 14 : 0);
        const qreal mid = pill.center().y();
        if (m_isFolder && calm()) {
            paintUiIcon(&p, QRectF(x, mid - 10, 20, 20), QStringLiteral("folder"), icon);
            x += 33;
        } else if (m_isFolder) {
            const QRectF badge(x - 1.5, mid - 12.0, 24.0, 24.0);
            p.setPen(m_drop ? QPen(Qt::white, 1.5) : QPen(Qt::NoPen));
            p.setBrush(m_dot);
            p.drawRoundedRect(badge, 7.0, 7.0);
            const QString icon = sidebarFolderIcon(m_meta.iconIndex);
            paintUiIcon(&p, QRectF(badge.center().x() - 8.0, badge.center().y() - 8.0, 16.0, 16.0),
                        icon.isEmpty() ? QStringLiteral("folder") : icon, Qt::white,
                        icon.isEmpty() ? QStringLiteral("ui") : QStringLiteral("folder"));
            x += 33;
        } else if (m_isTag) {
            const QRectF dot(x + 4.5, mid - 6.0, 12.0, 12.0);
            p.setPen(m_drop ? QPen(Qt::white, 1.5) : QPen(Qt::NoPen));
            p.setBrush(m_dot);
            p.drawEllipse(dot);
            x += 33;
        } else {
            if (m_icon == QLatin1String("trash"))
                paintTrash(p, QPointF(x + 10.5, mid), icon);
            else
                paintUiIcon(&p, QRectF(x, mid - 10.5, 21, 21), m_icon, icon);
            x += 33;
        }

        QFont f = font();
        int right = width() - 16;
        if (m_count > 0 && !calm()) {
            f.setPixelSize(13);
            f.setWeight(QFont::Medium);
            p.setFont(f);
            p.setPen(m_drop ? Qt::white : c.text2);
            const QString n = QString::number(m_count);
            p.drawText(QRect(right - 56, 0, 56, height() - 1), Qt::AlignRight | Qt::AlignVCenter, n);
            right -= QFontMetrics(f).horizontalAdvance(n) + 10;
        }
        f.setPixelSize(15);
        f.setWeight(m_active || m_drop ? QFont::DemiBold : calm() ? QFont::Weight(450) : QFont::Medium);
        p.setFont(f);
        p.setPen(m_drop ? QColor(Qt::white) : m_faded && !m_active ? c.text2 : c.text);
        p.drawText(QRect(x, 0, std::max(0, right - x), height() - 1), Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetrics(f).elidedText(m_label, Qt::ElideRight, std::max(0, right - x)));
    }

    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && rect().contains(event->pos()))
            emit clicked();
        QWidget::mouseReleaseEvent(event);
    }

    void contextMenuEvent(QContextMenuEvent* event) override {
        if (m_isFolder)
            emit menuRequested(m_meta, event->globalPos());
        else if (m_isTag)
            emit tagMenuRequested(m_tag, event->globalPos());
    }

private:
    void paintTrash(QPainter& p, const QPointF& c, const QColor& color) const {
        p.save();
        p.translate(c);
        p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        QPainterPath body;
        body.moveTo(-6.5, -4.5);
        body.lineTo(-5.5, 7.0);
        body.quadTo(-5.3, 8.5, -3.8, 8.5);
        body.lineTo(3.8, 8.5);
        body.quadTo(5.3, 8.5, 5.5, 7.0);
        body.lineTo(6.5, -4.5);
        p.drawPath(body);
        p.drawLine(QPointF(-2.0, -0.5), QPointF(-2.0, 5.0));
        p.drawLine(QPointF(2.0, -0.5), QPointF(2.0, 5.0));
        // Tapa con su asa, con la bisagra a la izquierda.
        p.translate(-8.0, -5.0);
        p.rotate(-38.0 * m_lid);
        p.drawLine(QPointF(0.0, 0.0), QPointF(16.0, 0.0));
        p.drawPolyline(QPolygonF{{5.5, 0.0}, {6.2, -2.8}, {9.8, -2.8}, {10.5, 0.0}});
        p.restore();
    }
    qreal m_lid = 0.0;
    QVariantAnimation* m_lidAnim = nullptr;
    QString m_icon;
    QString m_label;
    int m_count = 0;
    FolderMeta m_meta;
    TagInfo m_tag;
    QColor m_dot;
    bool m_isFolder = false;
    bool m_isTag = false;
    bool m_faded = false;
    bool m_active = false;
    bool m_drop = false;
    bool m_dark = false;
};

// Rótulo «Carpetas» / «Etiquetas»: al tocarlo se pliega; «+», en la tableta, crea una.
class SidebarSection : public QWidget {
    Q_OBJECT

public:
    SidebarSection(const QString& label, const QString& addTip, QWidget* parent = nullptr)
        : QWidget(parent)
        , m_label(label)
        , m_tip(addTip) {
        setFixedHeight(56);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setMouseTracking(true);
    }
    void setOpen(bool open) {
        m_open = open;
        update();
    }
    void setDark(bool dark) {
        m_dark = dark;
        update();
    }

signals:
    void toggled();
    void addClicked();

protected:
    QRect addRect() const { return QRect(width() - 40, 21, 28, 28); }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const SheetColors c = sheetColors(m_dark);
        QFont f = font();
        f.setPixelSize(13);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.setPen(c.text2);
        p.drawText(QRect(16, 21, width() - 64, 28), Qt::AlignLeft | Qt::AlignVCenter, m_label);
        if (!m_open || underMouse())
            paintUiIcon(&p, QRectF(16 + QFontMetrics(f).horizontalAdvance(m_label) + 6, 28, 14, 14),
                        m_open ? QStringLiteral("chevD") : QStringLiteral("chevR"), c.text3);
        if (calm())
            return;
        if (m_overAdd) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.fill);
            p.drawEllipse(QRectF(addRect()));
        }
        paintUiIcon(&p, QRectF(addRect()).adjusted(5.5, 5.5, -5.5, -5.5), QStringLiteral("plus"),
                    m_overAdd ? c.text : c.text2);
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override {
        m_overAdd = false;
        update();
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        const bool over = !calm() && addRect().contains(event->pos());
        if (over != m_overAdd) {
            m_overAdd = over;
            setToolTip(over ? m_tip : QString());
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton || !rect().contains(event->pos()))
            return;
        if (!calm() && addRect().adjusted(-4, -4, 8, 4).contains(event->pos()))
            emit addClicked();
        else
            emit toggled();
    }

private:
    QString m_label, m_tip;
    bool m_open = true;
    bool m_overAdd = false;
    bool m_dark = false;
};

// Ajustes, junto al nombre: se usa poco y no compite con la biblioteca.
class SidebarGearButton : public QWidget {
    Q_OBJECT

public:
    explicit SidebarGearButton(QWidget* parent = nullptr)
        : QWidget(parent) {
        setFixedSize(34, 34);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_Hover, true);
        setToolTip(QStringLiteral("Ajustes"));
        setAccessibleName(QStringLiteral("Ajustes"));
    }
    void setDark(bool dark) {
        m_dark = dark;
        update();
    }

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const SheetColors c = sheetColors(m_dark);
        if (underMouse()) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.fill);
            p.drawEllipse(QRectF(rect()));
        }
        paintUiIcon(&p, QRectF(rect()).adjusted(7, 7, -7, -7), QStringLiteral("gear"), underMouse() ? c.text : c.text2);
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && rect().contains(event->pos()))
            emit clicked();
    }

private:
    bool m_dark = false;
};

// Botón circular de descarga de actualización (flecha hacia abajo en círculo)
// que aparece en el pie del sidebar únicamente cuando hay una nueva versión.
class SidebarUpdateButton : public QWidget {
    Q_OBJECT

public:
    enum class State { Hidden, Available, Downloading, ReadyToInstall };

    explicit SidebarUpdateButton(QWidget* parent = nullptr)
        : QWidget(parent) {
        setFixedSize(34, 34);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_Hover, true);
        hide();
    }

    State state() const { return m_state; }

    void setAvailable(const QString& version, bool canInstallInApp) {
        m_version = version;
        m_canInstall = canInstallInApp;
        m_progress = 0;
        m_state = State::Available;
        setToolTip(canInstallInApp
                       ? QStringLiteral("Descargar e instalar Finily v%1").arg(version)
                       : QStringLiteral("Descargar Finily v%1").arg(version));
        show();
        update();
    }

    void setProgress(int percent) {
        if (m_state == State::Hidden)
            return;
        m_state = State::Downloading;
        m_progress = std::clamp(percent, 0, 100);
        setToolTip(QStringLiteral("Descargando Finily v%1 (%2%)…").arg(m_version).arg(m_progress));
        show();
        update();
    }

    void setReadyToInstall(const QString& version) {
        if (!version.isEmpty())
            m_version = version;
        m_progress = 100;
        m_state = State::ReadyToInstall;
        setToolTip(QStringLiteral("Reiniciar e instalar Finily v%1").arg(m_version));
        show();
        update();
    }

    void resetToAvailable() {
        if (m_version.isEmpty())
            return;
        m_progress = 0;
        m_state = State::Available;
        setToolTip(m_canInstall
                       ? QStringLiteral("Descargar e instalar Finily v%1").arg(m_version)
                       : QStringLiteral("Descargar Finily v%1").arg(m_version));
        show();
        update();
    }

    void setTheme(const HomePalette& pal, bool dark) {
        m_pal = pal;
        m_dark = dark;
        update();
    }

signals:
    void downloadClicked();
    void restartClicked();

protected:
    void paintEvent(QPaintEvent*) override {
        if (m_state == State::Hidden)
            return;

        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const tokens::Palette tk = homeTokens(m_dark);
        const QPointF c(width() * 0.5, height() * 0.5);

        const qreal radius = 12.5;
        const QRectF circleRect(c.x() - radius, c.y() - radius, radius * 2.0, radius * 2.0);
        const bool hovered = underMouse();

        if (m_state == State::ReadyToInstall) {
            QColor fill = tk.accent;
            if (hovered)
                fill = m_dark ? fill.lighter(110) : fill.darker(108);
            p.setPen(Qt::NoPen);
            p.setBrush(fill);
            p.drawEllipse(circleRect);

            // Checkmark blanco centrado
            QPen chkPen(QColor(255, 255, 255), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            p.setPen(chkPen);
            p.setBrush(Qt::NoBrush);
            QPainterPath chk;
            chk.moveTo(c.x() - 4.8, c.y() + 0.3);
            chk.lineTo(c.x() - 1.3, c.y() + 3.8);
            chk.lineTo(c.x() + 5.2, c.y() - 3.6);
            p.drawPath(chk);
            return;
        }

        // Fondo sutil circular con tinte de acento
        QColor tint = tk.accent;
        tint.setAlpha(hovered ? (m_dark ? 56 : 42) : (m_dark ? 32 : 22));
        p.setPen(Qt::NoPen);
        p.setBrush(tint);
        p.drawEllipse(circleRect);

        if (m_state == State::Downloading) {
            // Pista del anillo + arco de progreso horario desde las 12 en punto
            QColor track = tk.accent;
            track.setAlpha(m_dark ? 65 : 55);
            p.setPen(QPen(track, 1.8));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(circleRect);

            if (m_progress > 0) {
                QPen arcPen(tk.accent, 2.2, Qt::SolidLine, Qt::RoundCap);
                p.setPen(arcPen);
                const int spanAngle = -int(std::round((m_progress / 100.0) * 360.0 * 16.0));
                p.drawArc(circleRect, 90 * 16, spanAngle);
            }
        } else {
            // Borde circular nítido con acento
            QColor ring = tk.accent;
            ring.setAlpha(hovered ? 255 : (m_dark ? 220 : 210));
            p.setPen(QPen(ring, 1.65));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(circleRect);
        }

        // Flecha hacia abajo vectorial centrada dentro del círculo
        QPen arrowPen(tk.accent, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(arrowPen);
        p.setBrush(Qt::NoBrush);
        p.drawLine(QPointF(c.x(), c.y() - 4.8), QPointF(c.x(), c.y() + 4.4));
        QPainterPath head;
        head.moveTo(c.x() - 3.9, c.y() + 0.8);
        head.lineTo(c.x(), c.y() + 4.7);
        head.lineTo(c.x() + 3.9, c.y() + 0.8);
        p.drawPath(head);
    }

    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && rect().contains(event->pos())) {
            if (m_state == State::ReadyToInstall)
                emit restartClicked();
            else if (m_state == State::Available || m_state == State::Downloading)
                emit downloadClicked();
        }
    }

private:
    State m_state = State::Hidden;
    QString m_version;
    bool m_canInstall = false;
    int m_progress = 0;
    bool m_dark = false;
    HomePalette m_pal = homePaletteFor(false);
};

class SidebarBrandBadge : public QWidget {
public:
    explicit SidebarBrandBadge(QWidget* parent = nullptr)
        : QWidget(parent) {
        setFixedSize(32, 32);
        setAttribute(Qt::WA_StyledBackground, false);
    }

    void setDark(bool dark) {
        m_dark = dark;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        paintUiIcon(&p, QRectF(3, 3, 26.0, 26.0), QStringLiteral("brand-mark"), sheetColors(m_dark).text);
    }

private:
    bool m_dark = false;
};

HomeSidebar::HomeSidebar(QWidget* parent)
    : QWidget(parent) {
    setFixedWidth(kWidth);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    setAttribute(Qt::WA_StyledBackground, false);
    m_treeOpen = readAppSetting(QStringLiteral("home/foldersShown"), true).toBool();
    m_tagsOpen = readAppSetting(QStringLiteral("home/tagsOpen"), true).toBool();

    auto* col = new QVBoxLayout(this);
    col->setContentsMargins(12, 20, 8, 16);
    col->setSpacing(0);

    auto* head = new QHBoxLayout();
    head->setContentsMargins(12, 0, 6, 15);
    head->setSpacing(2);
    m_brandBadge = new SidebarBrandBadge(this);
    head->addWidget(m_brandBadge, 0, Qt::AlignVCenter);
    head->addSpacing(6);
    auto* brand = new QLabel(QStringLiteral("Finily"), this);
    brand->setObjectName(QStringLiteral("finilyBrandTitle"));
    brand->setMinimumWidth(0);
    head->addWidget(brand, 1, Qt::AlignVCenter);
    // Botón circular de descarga: solo visible cuando hay actualización.
    m_updateBtn = new SidebarUpdateButton(this);
    connect(m_updateBtn, &SidebarUpdateButton::downloadClicked, this, &HomeSidebar::updateActionRequested);
    connect(m_updateBtn, &SidebarUpdateButton::restartClicked, this, &HomeSidebar::updateRestartActionRequested);
    head->addWidget(m_updateBtn, 0, Qt::AlignVCenter);
    if (!calm()) {
        m_settingsBtn = new SidebarGearButton(this);
        connect(m_settingsBtn, &SidebarGearButton::clicked, this, &HomeSidebar::settingsRequested);
        head->addWidget(m_settingsBtn, 0, Qt::AlignVCenter);
    }
    col->addLayout(head);

    // Todo lo de debajo se desplaza junto.
    m_scroll = new QScrollArea(this);
    m_scroll->verticalScrollBar()->setSingleStep(kScrollStep);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->viewport()->setAutoFillBackground(false);
    auto* list = new QWidget(m_scroll);
    m_listLayout = new QVBoxLayout(list);
    m_listLayout->setContentsMargins(0, 0, 0, 0);
    m_listLayout->setSpacing(0);
    m_scroll->setWidget(list);
    list->setAutoFillBackground(false); // setWidget() lo activa y pinta un recuadro claro
    col->addWidget(m_scroll, 1);

    const auto nav = [this](const QString& icon, const QString& label, int section) {
        auto* row = new SidebarNavRow(icon, label, this);
        connect(row, &SidebarNavRow::clicked, this, [this, section] {
            setSelectedFilter(section);
            emit filterSelected(section);
        });
        return row;
    };
    m_docsRow = nav(QStringLiteral("docs"), QStringLiteral("Documentos"), NavDocs);
    m_listLayout->addWidget(m_docsRow);
    m_boardsRow = nav(QStringLiteral("board"), QStringLiteral("Pizarras"), NavBoards);
    m_listLayout->addWidget(m_boardsRow);
    m_notebooksRow = nav(QStringLiteral("book"), QStringLiteral("Cuadernos"), NavNotebooks);
    m_listLayout->addWidget(m_notebooksRow);
    m_pdfsRow = nav(QStringLiteral("pdf"), QStringLiteral("PDF"), NavPdfs);
    m_listLayout->addWidget(m_pdfsRow);
    m_favsRow = nav(QStringLiteral("star"), QStringLiteral("Favoritos"), NavFavs);
    m_listLayout->addWidget(m_favsRow);
    m_storeRow = nav(QStringLiteral("store"), QStringLiteral("Tienda"), NavStore);
    m_listLayout->addWidget(m_storeRow);
    m_trashRow = nav(QStringLiteral("trash"), QStringLiteral("Papelera"), NavTrash);
    if (calm()) // el tipo se elige en las pestañas de Documentos
        for (SidebarNavRow* row : {m_boardsRow, m_notebooksRow, m_pdfsRow})
            row->hide();
    else
        m_listLayout->addWidget(m_trashRow);

    m_foldersHead = new SidebarSection(QStringLiteral("Carpetas"), QStringLiteral("Nueva carpeta"), this);
    connect(m_foldersHead, &SidebarSection::toggled, this, [this] { setTreeOpen(!m_treeOpen); });
    connect(m_foldersHead, &SidebarSection::addClicked, this, &HomeSidebar::newFolderRequested);
    m_listLayout->addWidget(m_foldersHead);
    m_foldersRow = nav(QStringLiteral("folder"), QStringLiteral("Todas"), NavFolders);
    m_foldersRow->hide();
    m_listLayout->addWidget(m_foldersRow);
    m_treeLayout = new QVBoxLayout();
    m_treeLayout->setSpacing(0);
    m_listLayout->addLayout(m_treeLayout);

    m_tagsHead = new SidebarSection(QStringLiteral("Etiquetas"), QStringLiteral("Nueva etiqueta"), this);
    connect(m_tagsHead, &SidebarSection::toggled, this, [this] { setTagsOpen(!m_tagsOpen); });
    connect(m_tagsHead, &SidebarSection::addClicked, this, &HomeSidebar::newTagRequested);
    m_listLayout->addWidget(m_tagsHead);
    m_tagsLayout = new QVBoxLayout();
    m_tagsLayout->setSpacing(0);
    m_listLayout->addLayout(m_tagsLayout);
    m_listLayout->addStretch(1);

    col->addSpacing(8);
    m_updateBanner = new UpdateBanner(this);
    m_updateBanner->hide();
    col->addWidget(m_updateBanner);

    m_draftRow = new SidebarNavRow(QStringLiteral("restore"), QStringLiteral("Continuar borrador"), this);
    m_draftRow->setToolTip(QStringLiteral("Recuperar la última sesión autoguardada"));
    m_draftRow->hide();
    connect(m_draftRow, &SidebarNavRow::clicked, this, &HomeSidebar::continueDraftRequested);
    col->addWidget(m_draftRow);
    if (calm()) {
        m_settingsRow = new SidebarNavRow(QStringLiteral("gear"), tr("Ajustes"), this);
        m_settingsRow->setAccessibleName(tr("Ajustes"));
        connect(m_settingsRow, &SidebarNavRow::clicked, this, &HomeSidebar::settingsRequested);
        col->addWidget(m_settingsRow);
        col->addSpacing(4);
        m_trashRow->setFaded(true);
        col->addWidget(m_trashRow);
    }

    setTreeOpen(m_treeOpen);
    setTagsOpen(m_tagsOpen);
    refreshActive();
}

void HomeSidebar::setTreeOpen(bool open) {
    m_treeOpen = open;
    writeAppSetting(QStringLiteral("home/foldersShown"), open);
    m_foldersHead->setOpen(open);
    for (SidebarNavRow* row : std::as_const(m_folderRows))
        row->setVisible(open);
}

void HomeSidebar::setTagsOpen(bool open) {
    m_tagsOpen = open;
    writeAppSetting(QStringLiteral("home/tagsOpen"), open);
    m_tagsHead->setOpen(open);
    for (SidebarNavRow* row : std::as_const(m_tagRows))
        row->setVisible(open);
}

void HomeSidebar::refreshActive() {
    m_boardsRow->setActive(m_selectedFilter == NavBoards);
    m_notebooksRow->setActive(m_selectedFilter == NavNotebooks);
    m_pdfsRow->setActive(m_selectedFilter == NavPdfs);
    m_docsRow->setActive(m_selectedFilter == NavDocs
                         || (calm() && m_selectedFilter >= NavBoards && m_selectedFilter <= NavPdfs));
    m_favsRow->setActive(m_selectedFilter == NavFavs);
    m_storeRow->setActive(m_selectedFilter == NavStore);
    m_foldersRow->setActive(m_selectedFilter == NavFolders);
    m_trashRow->setActive(m_selectedFilter == NavTrash);

    const bool folderSelectable = m_selectedFilter < 0 && m_selectedTag.isEmpty();
    for (SidebarNavRow* row : m_folderRows)
        row->setActive(folderSelectable && row->meta().relativePath == m_selectedFolder);

    const bool tagSelectable = m_selectedFilter < 0 && !m_selectedTag.isEmpty();
    for (SidebarNavRow* row : m_tagRows)
        row->setActive(tagSelectable && row->tag().id == m_selectedTag);
}

void HomeSidebar::setUpdateAvailable(const QString& version, bool canInstallInApp) {
    if (m_updateBtn)
        m_updateBtn->setAvailable(version, canInstallInApp);
}

void HomeSidebar::setUpdateDownloadProgress(int percent) {
    if (m_updateBtn)
        m_updateBtn->setProgress(percent);
}

void HomeSidebar::setUpdateReadyToInstall(const QString& version) {
    if (m_updateBtn)
        m_updateBtn->setReadyToInstall(version);
}

void HomeSidebar::resetUpdateButtonState() {
    if (m_updateBtn)
        m_updateBtn->resetToAvailable();
}

void HomeSidebar::setSelectedFilter(int filterIndex) {
    m_selectedFilter = (filterIndex >= NavDocs && filterIndex <= NavStore) ? filterIndex : NavDocs;
    m_selectedFolder.clear();
    m_selectedTag.clear();
    refreshActive();
}

void HomeSidebar::setSelectedFolder(const QString& relativePath) {
    m_selectedFilter = -1;
    m_selectedFolder = relativePath;
    m_selectedTag.clear();
    refreshActive();
}

void HomeSidebar::setSelectedTag(const QString& tagId) {
    m_selectedFilter = -1;
    m_selectedFolder.clear();
    m_selectedTag = tagId;
    if (!tagId.isEmpty() && !m_tagsOpen)
        setTagsOpen(true);
    refreshActive();
}

void HomeSidebar::setFolders(const QVector<FolderMeta>& folders) {
    for (SidebarNavRow* old : std::as_const(m_folderRows)) {
        m_treeLayout->removeWidget(old);
        old->hide();
        old->deleteLater(); // puede ser la fila que se acaba de tocar
    }
    m_folderRows.clear();
    for (const FolderMeta& meta : folders) {
        auto* row = new SidebarNavRow(QString(), meta.name, this);
        row->makeTreeItem(meta);
        row->setDark(m_dark);
        const QString rel = meta.relativePath;
        connect(row, &SidebarNavRow::clicked, this, [this, rel] {
            setSelectedFolder(rel);
            emit folderSelected(rel);
        });
        connect(row, &SidebarNavRow::menuRequested, this, &HomeSidebar::folderMenuRequested);
        m_treeLayout->addWidget(row);
        m_folderRows.append(row);
    }
    m_foldersRow->setCount(int(std::count_if(folders.begin(), folders.end(),
                                             [](const FolderMeta& f) { return f.depth == 0; })));
    m_foldersHead->setVisible(!calm() || !folders.isEmpty()); // un título sin nada debajo sobra
    setTreeOpen(m_treeOpen);
    refreshActive();
}

void HomeSidebar::setTags(const QVector<TagInfo>& tags) {
    for (SidebarNavRow* old : std::as_const(m_tagRows)) {
        m_tagsLayout->removeWidget(old);
        old->hide();
        old->deleteLater(); // puede ser la fila que se acaba de tocar
    }
    m_tagRows.clear();
    for (const TagInfo& tag : tags) {
        auto* row = new SidebarNavRow(QString(), tag.name, this);
        row->makeTagItem(tag);
        row->setDark(m_dark);
        const QString tagId = tag.id;
        connect(row, &SidebarNavRow::clicked, this, [this, tagId] {
            setSelectedTag(tagId);
            emit tagSelected(tagId);
        });
        connect(row, &SidebarNavRow::tagMenuRequested, this, &HomeSidebar::tagMenuRequested);
        m_tagsLayout->addWidget(row);
        m_tagRows.append(row);
    }
    m_tagsHead->setVisible(!calm() || !tags.isEmpty());
    setTagsOpen(m_tagsOpen);
    refreshActive();
}

void HomeSidebar::setDraftVisible(bool visible) {
    m_draftRow->setVisible(visible);
}

void HomeSidebar::setCounts(int documents, int favorites, int boards, int notebooks, int pdfs, const QHash<QString, int>& byTag, const QHash<QString, int>& byFolder) {
    m_docsRow->setCount(documents);
    m_boardsRow->setCount(boards);
    m_notebooksRow->setCount(notebooks);
    m_pdfsRow->setCount(pdfs);
    for (auto* row : std::as_const(m_folderRows))
        row->setCount(byFolder.value(row->meta().relativePath));
    m_favsRow->setCount(favorites);
    for (SidebarNavRow* row : std::as_const(m_tagRows))
        row->setCount(byTag.value(row->tag().id));
}

void HomeSidebar::setTrashCount(int count) {
    m_trashRow->setCount(count);
}

SidebarDrop HomeSidebar::dropAt(const QPoint& globalPos) const {
    if (!isVisible())
        return {};
    const auto over = [&](const QWidget* w) {
        return w->isVisible() && w->rect().contains(w->mapFromGlobal(globalPos));
    };
    if (over(m_trashRow))
        return {SidebarDrop::Trash, {}, {}};
    if (!over(m_scroll->viewport()))
        return {};
    if (over(m_favsRow))
        return {SidebarDrop::Favorites, {}, {}};
    for (const SidebarNavRow* row : m_folderRows)
        if (over(row))
            return {SidebarDrop::Folder, row->meta().relativePath, row->meta().name};
    for (const SidebarNavRow* row : m_tagRows)
        if (over(row))
            return {SidebarDrop::Tag, row->tag().id, row->tag().name};
    return {};
}

QPoint HomeSidebar::trashIconCenter() const {
    return m_trashRow->mapTo(this, m_trashRow->iconCenter());
}

void HomeSidebar::setTrashOpen(bool open) {
    m_trashRow->setLidOpen(open);
}

void HomeSidebar::setDropHighlight(const SidebarDrop& drop) {
    m_trashRow->setDropHighlight(drop.kind == SidebarDrop::Trash);
    m_favsRow->setDropHighlight(drop.kind == SidebarDrop::Favorites);
    for (SidebarNavRow* row : std::as_const(m_folderRows))
        row->setDropHighlight(drop.kind == SidebarDrop::Folder && row->meta().relativePath == drop.id);
    for (SidebarNavRow* row : std::as_const(m_tagRows))
        row->setDropHighlight(drop.kind == SidebarDrop::Tag && row->tag().id == drop.id);
}

void HomeSidebar::setPanelWidth(int width) {
    m_panelWidth = std::clamp(width, 0, kWidth);
    setFixedWidth(m_panelWidth);
}

void HomeSidebar::applyTheme(const HomePalette& pal, bool dark) {
    m_dark = dark;
    m_brandBadge->setDark(dark);
    for (SidebarNavRow* row : {m_docsRow, m_boardsRow, m_notebooksRow, m_pdfsRow, m_favsRow, m_storeRow, m_foldersRow, m_draftRow, m_trashRow})
        row->setDark(dark);
    if (m_settingsBtn) m_settingsBtn->setDark(dark);
    if (m_settingsRow) m_settingsRow->setDark(dark);
    for (SidebarNavRow* row : std::as_const(m_folderRows))
        row->setDark(dark);
    for (SidebarNavRow* row : std::as_const(m_tagRows))
        row->setDark(dark);
    m_foldersHead->setDark(dark);
    m_tagsHead->setDark(dark);
    m_updateBtn->setTheme(pal, dark);
    m_updateBanner->applyTheme(pal, dark);
    update();
}

} // namespace finily

#include "HomeSidebar.moc"
