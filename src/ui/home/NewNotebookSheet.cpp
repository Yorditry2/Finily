#include "ui/home/NewNotebookSheet.h"

#include "engine/PageTemplates.h"
#include "engine/UserTemplates.h"

#include "ui/DesignTokens.h"
#include "ui/FileDialogs.h"
#include "ui/Notices.h"
#include "ui/UiIcons.h"
#include "ui/home/BoardColorPopover.h"
#include "ui/home/HomeMenu.h"
#include "ui/home/SheetWidgets.h"

#include <QApplication>
#ifdef FINILY_DEV_SNAPSHOTS
#include <QElapsedTimer>
#include <QFile>
#endif
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QScrollArea>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include "ui/home/LibraryObjects.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace finily {
namespace {

const int kCardW = tabletUi() ? 1000 : 880;
constexpr int kCardH = 620;
const int kOptionsW = tabletUi() ? 430 : 386;
constexpr int kFormats = 7;
int offeredFormats() { return tabletUi() ? kFormats : kFormats - 1; } // «Tableta» solo se ofrece en la tableta
constexpr int kFrame = 7;
constexpr double kSpacingScales[] = {0.8, 1.0, 1.4, 2.0};

const QVector<QColor>& quickPaperColors() {
    static const QVector<QColor> kColors = {
        QColor("#FFFFFF"), QColor("#F8F4E8"), QColor("#EFF1F5"),
        QColor("#16302A"), QColor("#1B2A4A"), QColor("#1A1B22"),
    };
    return kColors;
}

const QStringList& quickPaperNames() {
    static const QStringList kNames = {
        QStringLiteral("Blanco"), QStringLiteral("Crema"), QStringLiteral("Gris"),
        QStringLiteral("Verde"), QStringLiteral("Azul"), QStringLiteral("Negro"),
    };
    return kNames;
}

struct TemplateOption {
    BackgroundTemplate tpl;
    const char* label;
};

const QVector<TemplateOption>& specialTemplates() {
    static const QVector<TemplateOption> kTemplates = {
        {BackgroundTemplate::Blank, "Ninguna"},
        {BackgroundTemplate::Schedule, "Horario"},
        {BackgroundTemplate::WeekPlan, "Plan de la semana"},
        {BackgroundTemplate::CornellNotes, "Apuntes Cornell"},
        {BackgroundTemplate::ClassBoard, "Pizarra del profe"},
        {BackgroundTemplate::TodoList, "Pendientes"},
        {BackgroundTemplate::Flashcards, "Fichas de repaso"},
        {BackgroundTemplate::Engineering, "Milimetrado"},
        {BackgroundTemplate::Isometric, "Isométrica"},
        {BackgroundTemplate::TwoColumn, "Dos columnas"},
        {BackgroundTemplate::School, "Escolar"},
    };
    return kTemplates;
}

QString specialTemplateLabel(BackgroundTemplate tpl) {
    if (isUserTemplate(tpl)) {
        const QString name = userTemplateName(tpl);
        return name.size() > 22 ? name.left(21) + QStringLiteral("…") : name;
    }
    for (const TemplateOption& opt : specialTemplates())
        if (opt.tpl == tpl && tpl != BackgroundTemplate::Blank)
            return QString::fromUtf8(opt.label);
    return QStringLiteral("Ninguna");
}

QFont nbFont(qreal px, QFont::Weight weight) {
    QFont f = QApplication::font();
    f.setPixelSize(qRound(px));
    f.setWeight(weight);
    return f;
}

qreal formatRatio(PageFormat f) { // ancho / alto
    switch (f) {
        case PageFormat::A4Landscape: return 1123.0 / 794.0;
        case PageFormat::Slide16x9: return 16.0 / 9.0;
        case PageFormat::A5: return 560.0 / 794.0;
        case PageFormat::A5Landscape: return 794.0 / 560.0;
        case PageFormat::Letter: return 816.0 / 1056.0;
        case PageFormat::LetterLandscape: return 1056.0 / 816.0;
        case PageFormat::Legal: return 816.0 / 1344.0;
        case PageFormat::LegalLandscape: return 1344.0 / 816.0;
        case PageFormat::Square: return 1.0;
        case PageFormat::Tablet: return 1.6;
        case PageFormat::TabletPortrait: return 1.0 / 1.6;
        default: return 794.0 / 1123.0;
    }
}

bool isFormatLandscape(PageFormat f) {
    return f == PageFormat::A4Landscape || f == PageFormat::A5Landscape
        || f == PageFormat::LetterLandscape || f == PageFormat::LegalLandscape
        || f == PageFormat::Slide16x9 || f == PageFormat::Tablet;
}

bool formatSupportsOrientation(PageFormat f) {
    return f != PageFormat::Square && f != PageFormat::Slide16x9;
}

int baseFormatIndex(PageFormat f) {
    switch (f) {
        case PageFormat::A5:
        case PageFormat::A5Landscape: return 1;
        case PageFormat::Letter:
        case PageFormat::LetterLandscape: return 2;
        case PageFormat::Legal:
        case PageFormat::LegalLandscape: return 3;
        case PageFormat::Square: return 4;
        case PageFormat::Slide16x9: return 5;
        case PageFormat::Tablet:
        case PageFormat::TabletPortrait: return 6;
        default: return 0;
    }
}

PageFormat resolvePageFormat(int baseIdx, bool landscape) {
    switch (baseIdx) {
        case 1: return landscape ? PageFormat::A5Landscape : PageFormat::A5;
        case 2: return landscape ? PageFormat::LetterLandscape : PageFormat::Letter;
        case 3: return landscape ? PageFormat::LegalLandscape : PageFormat::Legal;
        case 4: return PageFormat::Square;
        case 5: return PageFormat::Slide16x9;
        case 6: return landscape ? PageFormat::Tablet : PageFormat::TabletPortrait;
        default: return landscape ? PageFormat::A4Landscape : PageFormat::A4;
    }
}

QString baseFormatTitle(int baseIdx) {
    static const char* kNames[kFormats] = {"A4", "A5", "Carta", "Legal", "1:1", "16:9", "Tableta"};
    return QString::fromUtf8(kNames[std::clamp(baseIdx, 0, kFormats - 1)]);
}

QString formatDimensionsLabel(int baseIdx, bool landscape) {
    switch (baseIdx) {
        case 0: return landscape ? QStringLiteral("297 × 210 mm") : QStringLiteral("210 × 297 mm");
        case 1: return landscape ? QStringLiteral("210 × 148 mm") : QStringLiteral("148 × 210 mm");
        case 2: return landscape ? QStringLiteral("279 × 216 mm") : QStringLiteral("216 × 279 mm");
        case 3: return landscape ? QStringLiteral("356 × 216 mm") : QStringLiteral("216 × 356 mm");
        case 4: return QStringLiteral("Cuadrado");
        case 5: return QStringLiteral("Panorámica");
        case 6: return QStringLiteral("Llena la pantalla");
        default: return {};
    }
}

} // namespace

// ---------------------------------------------------------------- cuaderno en vivo
// El cuaderno en grande. La hoja y la tapa se dibujan una sola vez a imagen; al abrir,
// cerrar o girar solo se colocan con perspectiva, así cada cuadro cuesta muy poco.
class NotebookStage : public QWidget {
public:
    explicit NotebookStage(QWidget* parent)
        : QWidget(parent) {
        m_turn = new QVariantAnimation(this);
        m_turn->setDuration(tokens::motion::Travel);
        m_turn->setEasingCurve(tokens::motion::glide());
        connect(m_turn, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            m_open = v.toReal();
            update();
        });
        m_resize = new QVariantAnimation(this);
        m_resize->setDuration(tokens::motion::Slide);
        m_resize->setEasingCurve(tokens::motion::glide());
        connect(m_resize, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            m_size = v.toSizeF();
            update();
        });
    }

    void setState(const NewDocumentSpec& spec, bool dark) {
        m_spec = spec;
        m_dark = dark;
        const QSizeF target = bookSize(spec.format);
        if (target != m_target) {
            m_resize->stop();
            m_target = target;
            if (isVisible() && !m_size.isEmpty()) {
                m_resize->setStartValue(m_size);
                m_resize->setEndValue(target);
                m_resize->start();
            } else {
                m_size = target;
            }
        }
        m_page = {}; // se redibujan al pintar
        m_cover = {};
        update();
    }

    void setOpen(bool open, bool animated) {
        const qreal to = open ? 1.0 : 0.0;
        m_turn->stop();
        if (animated && isVisible()) {
            m_turn->setStartValue(m_open);
            m_turn->setEndValue(to);
            m_turn->start();
        } else {
            m_open = to;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent*) override {
#ifdef FINILY_DEV_SNAPSHOTS
        QElapsedTimer clock;
        clock.start();
#endif
        if (m_page.isNull())
            renderLayers();
        QPainter p(this);
        p.fillRect(rect(), sheetColors(m_dark).menu);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);

        const qreal tilt = 1.0 - m_open;
        p.setTransform(place(0.0, tilt));
        p.drawImage(QPointF(-kMargin, -kMargin), m_page);

        const qreal swing = 104.0 * m_open;
        const QTransform cover = place(swing, tilt);
        // Pasado el canto, la tapa ya no mira hacia nosotros y deja de verse.
        const QPointF a = cover.map(QPointF(0, 0)), b = cover.map(QPointF(m_target.width(), 0));
        if (swing < 90.0 && b.x() > a.x() + 0.5) {
            p.setTransform(cover);
            p.drawImage(QPointF(-kEdge, -kEdge), m_cover);
            if (m_open > 0.001) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(0, 0, 0, int(70 * std::sin(swing * std::numbers::pi / 180.0))));
                p.drawPath(bookShape());
            }
        }
#ifdef FINILY_DEV_SNAPSHOTS
        // Solo desarrollo: FINILY_BOOK_TIMES=archivo apunta apertura y milisegundos de cada cuadro.
        p.end();
        const qint64 ns = clock.nsecsElapsed();
        static const QString out = qEnvironmentVariable("FINILY_BOOK_TIMES");
        if (QFile f(out); !out.isEmpty() && f.open(QIODevice::Append))
            f.write(QStringLiteral("%1 %2\n").arg(m_open, 0, 'f', 4).arg(double(ns) / 1e6, 0, 'f', 3).toUtf8());
#endif
    }

private:
    static constexpr int kMargin = 12; // sitio para el canto de las hojas
    static constexpr int kEdge = 2;    // borde transparente: suaviza la orilla al girar

    static QSizeF bookSize(PageFormat f) {
        const qreal r = formatRatio(f);
        const qreal room = tabletUi() ? 1.7 : 1.0; // a pantalla completa hay sitio para verlo en grande
        const qreal w = room * (r > 1.0 ? 250.0 : 300.0 * r / std::max(1.0, 1.25 * r));
        return {std::round(w), std::round(w / r)};
    }

    // Coloca el plano de la tapa u hoja: gira por el lomo `swing` grados y luego todo
    // el cuaderno queda ladeado según `tilt`. Perspectiva de 1500 px, como en la maqueta.
    QTransform place(qreal swing, qreal tilt) const {
        const auto rad = [](qreal d) { return d * std::numbers::pi / 180.0; };
        const qreal s = rad(-swing), rx = rad(5.0 * tilt), ry = rad(-20.0 * tilt);
        // Con poco alto se centra y se encoge, para que la tapa nunca se corte.
        const QPointF center(width() / 2.0, tabletUi() ? height() / 2.0 : std::max(height() / 2.0, height() - 192.0));
        qreal fit = std::min(1.0, (height() - 20.0) / (m_size.height() * 1.06));
        if (tabletUi())
            fit = std::min(fit, (width() - 20.0) / (m_size.width() * 1.06));
        const qreal w = m_size.width() * fit, h = m_size.height() * fit;
        const auto at = [&](qreal u, qreal v) {
            qreal x = -w / 2.0 + u * w * std::cos(s), y = (v - 0.5) * h, z = -u * w * std::sin(s);
            const qreal y1 = y * std::cos(rx) - z * std::sin(rx), z1 = y * std::sin(rx) + z * std::cos(rx);
            const qreal x2 = x * std::cos(ry) + z1 * std::sin(ry), z2 = -x * std::sin(ry) + z1 * std::cos(ry);
            const qreal k = 1500.0 / (1500.0 - z2);
            return center + QPointF(x2 * k, y1 * k);
        };
        const qreal iw = m_target.width(), ih = m_target.height();
        QTransform t;
        QTransform::quadToQuad(QPolygonF({{0, 0}, {iw, 0}, {iw, ih}, {0, ih}}),
                               QPolygonF({at(0, 0), at(1, 0), at(1, 1), at(0, 1)}), t);
        return t;
    }

    // Esquinas de 5 px junto al lomo y 16 px al otro lado.
    QPainterPath bookShape() const {
        const qreal w = m_target.width(), h = m_target.height(), a = 5.0, b = 16.0;
        QPainterPath s;
        s.moveTo(a, 0);
        s.lineTo(w - b, 0);
        s.arcTo(w - 2 * b, 0, 2 * b, 2 * b, 90, -90);
        s.lineTo(w, h - b);
        s.arcTo(w - 2 * b, h - 2 * b, 2 * b, 2 * b, 0, -90);
        s.lineTo(a, h);
        s.arcTo(0, h - 2 * a, 2 * a, 2 * a, 270, -90);
        s.lineTo(0, a);
        s.arcTo(0, 0, 2 * a, 2 * a, 180, -90);
        return s;
    }

    QImage layer(int margin) const {
        const qreal dpr = devicePixelRatioF();
        QImage img((m_target + QSizeF(2 * margin, 2 * margin)).toSize() * dpr, QImage::Format_ARGB32_Premultiplied);
        img.setDevicePixelRatio(dpr);
        img.fill(Qt::transparent);
        return img;
    }

    void renderLayers() {
        const QPainterPath shape = bookShape();
        const QRectF box(QPointF(0, 0), m_target);

        m_page = layer(kMargin);
        {
            QPainter p(&m_page);
            p.setRenderHint(QPainter::Antialiasing);
            p.translate(kMargin, kMargin);
            p.setPen(Qt::NoPen);
            const auto sheetEdge = [&](qreal in, qreal dx, qreal dy, const QColor& c) {
                p.setBrush(c);
                p.drawRoundedRect(box.adjusted(in + dx, in + dy, dx - in, dy - in), 15, 15);
            };
            // Las hojas de detrás son del mismo papel, un poco en sombra (o más claras si es oscuro).
            const QColor paper = effectiveThemeConfig(m_spec.theme, m_spec.customBackground).background;
            const auto behind = [&](qreal amount) {
                const qreal to = isDarkPaper(paper) ? 1.0 : 0.0;
                const auto mix = [&](float c) { return float(c + (to - c) * amount); };
                return QColor::fromRgbF(mix(paper.redF()), mix(paper.greenF()), mix(paper.blueF()));
            };
            sheetEdge(2, 7, 6, behind(0.26));
            sheetEdge(1, 4, 3, behind(0.15));
            p.setBrush(paper);
            p.drawPath(shape);
            p.setClipPath(shape);
            p.setOpacity(isPageTemplate(m_spec.tpl) ? 1.0 : 0.45); // en pequeño la trama se ve más cerrada
            paintPattern(p, box, m_spec.tpl, 32.0 * m_spec.templateScale * box.width() / (box.width() > box.height() ? 1123.0 : 794.0), isDarkPaper(paper));
            p.setOpacity(1.0);
            p.setClipping(false);
            p.setPen(QPen(isDarkPaper(paper) ? QColor(255, 255, 255, 40) : QColor(0, 0, 0, 30), 1.0)); // papel blanco sobre ventana blanca
            p.setBrush(Qt::NoBrush);
            p.drawPath(shape);
        }

        m_cover = layer(kEdge);
        QPainter p(&m_cover);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(kEdge, kEdge);
        const QColor base = coverColors().at(std::clamp(m_spec.cover.colorIndex, 0, int(coverColors().size()) - 1));
        p.setPen(Qt::NoPen);
        p.setBrush(base);
        p.drawPath(shape);
        p.setClipPath(shape);
        if (!m_spec.cover.designId.isEmpty())
            libobj::paintCoverDesign(p, box, base, m_spec.cover.designId);
        p.fillRect(QRectF(0, 0, 13, box.height()), QColor(0, 0, 0, 61));
        p.fillRect(QRectF(13, 0, 2, box.height()), QColor(255, 255, 255, 36));
        QLinearGradient sheen(0, 0, box.width() * 0.5, box.width() * 0.18);
        sheen.setColorAt(0.0, QColor(255, 255, 255, 61));
        sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
        p.fillRect(box, sheen);
        p.setClipping(false);
        p.setPen(QPen(QColor(255, 255, 255, 50), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(shape);
        if (m_spec.cover.designId.isEmpty() && m_spec.cover.iconIndex > 0) {
            const qreal d = std::min(box.width(), box.height()) * 0.32;
            paintUiIcon(&p, QRectF(box.center().x() - d / 2 + 6, box.center().y() - d / 2, d, d),
                        coverSymbol(m_spec.cover.iconIndex), QColor(255, 255, 255, 235), QStringLiteral("folder"));
        }
    }

    NewDocumentSpec m_spec;
    bool m_dark = false;
    qreal m_open = 0.0; // 0 tapa cerrada, 1 abierta
    QSizeF m_size, m_target;
    QImage m_page, m_cover;
    QVariantAnimation* m_turn = nullptr;
    QVariantAnimation* m_resize = nullptr;
};

// ---------------------------------------------------------------- tamaños de hoja
class FormatPopover : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal progress READ progress WRITE setProgress)
public:
    static constexpr int kMargin = 20;
    static constexpr int kRowH = 44;
    static constexpr int kPad = 8;

    explicit FormatPopover(QWidget* parent)
        : QWidget(parent) {
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        m_anim = new QPropertyAnimation(this, "progress", this);
        connect(m_anim, &QPropertyAnimation::finished, this, [this] {
            if (m_closing) {
                hide();
                m_closing = false;
            }
        });
        hide();
    }

    qreal progress() const { return m_progress; }
    void setProgress(qreal p) {
        m_progress = p;
        update();
    }
    bool isClosing() const { return m_closing; }
    void setDark(bool dark) { m_dark = dark; update(); }

    void popup(const QRect& anchorInParent, int currentBaseIdx, bool landscape) {
        if (!parentWidget())
            return;
        m_anim->stop();
        m_closing = false;
        setAttribute(Qt::WA_TransparentForMouseEvents, false);
        if (isVisible())
            hide();

        m_currentBase = std::clamp(currentBaseIdx, 0, kFormats - 1);
        m_landscape = landscape;
        m_hover = -1;
        setGeometry(parentWidget()->rect());

        const int w = 300;
        const int h = kPad * 2 + offeredFormats() * kRowH;
        const int x = std::clamp(anchorInParent.right() - w - 8, 12, std::max(12, width() - w - 12));
        int y = anchorInParent.bottom() + 6;
        if (y + h > height() - 12 && anchorInParent.top() - 6 - h >= 12)
            y = anchorInParent.top() - 6 - h;
        y = std::clamp(y, 12, std::max(12, height() - h - 12));
        m_cardRect = QRect(x, y, w, h);

        setProgress(0.0);
        show();
        raise();
        setFocus(Qt::PopupFocusReason);

        tokens::motion::run(m_anim, 0.0, true);
    }

    void closePopover() {
        if (!isVisible() || m_closing)
            return;
        m_closing = true;
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        tokens::motion::run(m_anim, m_progress, false);
    }

signals:
    void picked(int baseIndex);

protected:
    int hitRow(const QPointF& pos) const {
        for (int i = 0; i < offeredFormats(); ++i) {
            const QRectF r(m_cardRect.left() + kPad, m_cardRect.top() + kPad + i * kRowH,
                           m_cardRect.width() - 2 * kPad, kRowH);
            if (r.contains(pos))
                return i;
        }
        return -1;
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        tokens::motion::applyEntry(p, m_progress, QPointF(m_cardRect.center().x(), m_cardRect.top()));
        const auto pal = homeTokens(m_dark);
        paintSheetPanel(p, QRectF(m_cardRect), tokens::radius::Panel, sheetColors(m_dark).menu, m_dark);

        for (int i = 0; i < offeredFormats(); ++i) {
            const QRectF r(m_cardRect.left() + kPad, m_cardRect.top() + kPad + i * kRowH,
                           m_cardRect.width() - 2 * kPad, kRowH);
            const bool active = (i == m_currentBase);
            if (active || i == m_hover) {
                p.setPen(Qt::NoPen);
                p.setBrush(active ? pal.soft : pal.hover);
                p.drawRoundedRect(r.adjusted(0, 1, 0, -1), 13, 13);
            }

            const PageFormat fmt = resolvePageFormat(i, m_landscape);
            const qreal ratio = formatRatio(fmt);
            const qreal maxS = 14.0;
            const qreal sw = (ratio >= 1.0) ? maxS : maxS * ratio;
            const qreal sh = (ratio >= 1.0) ? maxS / ratio : maxS;
            const QRectF icon(r.left() + 10.0 + (14.0 - sw) / 2.0, r.center().y() - sh / 2.0, sw, sh);
            p.setPen(QPen(active ? pal.text : pal.icon, 1.3));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(icon, 2.0, 2.0);

            p.setFont(nbFont(16, active ? QFont::DemiBold : QFont::Medium));
            p.setPen(pal.text);
            p.drawText(QRectF(r.left() + 36, r.top(), 66, r.height()),
                       Qt::AlignVCenter | Qt::AlignLeft, baseFormatTitle(i));

            p.setFont(nbFont(14, QFont::Normal));
            p.setPen(pal.muted);
            p.drawText(QRectF(r.left() + 106, r.top(), r.width() - 136, r.height()),
                       Qt::AlignVCenter | Qt::AlignLeft, formatDimensionsLabel(i, m_landscape));

            if (active)
                paintUiIcon(&p, QRectF(r.right() - 22, r.center().y() - 7, 14, 14), QStringLiteral("check"), pal.accent);
        }
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        if (m_closing)
            return;
        const int h = hitRow(e->position());
        if (h != m_hover) {
            m_hover = h;
            update();
        }
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (m_closing)
            return;
        if (!m_cardRect.contains(e->pos()))
            closePopover();
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        if (m_closing || e->button() != Qt::LeftButton)
            return;
        const int h = hitRow(e->position());
        if (h >= 0) {
            closePopover();
            emit picked(h);
        }
    }

    void keyPressEvent(QKeyEvent* e) override {
        if (e->key() == Qt::Key_Escape) {
            closePopover();
            e->accept();
            return;
        }
        QWidget::keyPressEvent(e);
    }

private:
    QRect m_cardRect;
    QPropertyAnimation* m_anim = nullptr;
    qreal m_progress = 1.0;
    int m_currentBase = 0;
    int m_hover = -1;
    bool m_landscape = false;
    bool m_dark = false;
    bool m_closing = false;
};

// ---------------------------------------------------------------- galería de portadas y plantillas
class GalleryHeader : public SheetPiece {
    Q_OBJECT
public:
    GalleryHeader(const QString& title, QWidget* parent = nullptr)
        : SheetPiece(parent)
        , m_title(title) {
        setFixedHeight(52);
        setMouseTracking(true);
    }

signals:
    void backClicked();

protected:
    QRectF backRect() const { return QRectF(kFrame, 8, 38, 38); }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        begin(p);
        const QRectF br = backRect();
        p.setPen(QPen(m_c.edge, 0.75));
        p.setBrush(m_hoverBack ? (m_dark ? QColor(0x36, 0x36, 0x3B) : QColor(0xE8, 0xE8, 0xED)) : m_c.group);
        p.drawEllipse(br.adjusted(0.5, 0.5, -0.5, -0.5));
        paintUiIcon(&p, QRectF(br.center().x() - 9, br.center().y() - 9, 18, 18),
                    QStringLiteral("chevL"), m_c.text);
        p.setFont(nbFont(17, QFont::DemiBold));
        p.setPen(m_c.text);
        p.drawText(QRectF(kFrame + 50, 2, width() - 50, height() - 2), Qt::AlignLeft | Qt::AlignVCenter, m_title);
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        const bool h = backRect().contains(e->position());
        if (h != m_hoverBack) {
            m_hoverBack = h;
            setCursor(h ? Qt::PointingHandCursor : Qt::ArrowCursor);
            update();
        }
    }

    void leaveEvent(QEvent*) override {
        m_hoverBack = false;
        setCursor(Qt::ArrowCursor);
        update();
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && backRect().adjusted(-4, -4, 4, 4).contains(e->position()))
            emit backClicked();
    }

private:
    QString m_title;
    bool m_hoverBack = false;
};

class GalleryTile : public SheetPiece {
    Q_OBJECT
public:
    GalleryTile(QString label, QString designId, QWidget* parent = nullptr)
        : SheetPiece(parent)
        , m_label(std::move(label))
        , m_designId(std::move(designId))
        , m_isCover(true) {
        init();
    }

    GalleryTile(QString label, BackgroundTemplate tpl, QWidget* parent = nullptr)
        : SheetPiece(parent)
        , m_label(std::move(label))
        , m_tpl(tpl)
        , m_isCover(false) {
        init();
    }

    struct AddTag {};
    GalleryTile(AddTag, QWidget* parent)
        : SheetPiece(parent)
        , m_label(QStringLiteral("Añadir"))
        , m_isCover(false)
        , m_isAdd(true) {
        init();
    }

    // Las propias se pueden quitar: clic derecho o mantener presionada.
    void enableMenu() {
        m_hold = new QTimer(this);
        m_hold->setSingleShot(true);
        m_hold->setInterval(550);
        connect(m_hold, &QTimer::timeout, this, [this] {
            m_held = true;
            emit menuRequested(m_pressedAt);
        });
    }

    const QString& designId() const { return m_designId; }

    void setCoverColor(const QColor& color) {
        if (m_color != color) {
            m_color = color;
            update();
        }
    }

    void setSelected(bool on) {
        if (m_selected != on) {
            m_selected = on;
            update();
        }
    }

signals:
    void clicked();
    void menuRequested(const QPoint& globalPos);

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        begin(p);
        const QRectF thumb(kFrame, kFrame - (m_hover ? 3.0 : 0.0), width() - 2.0 * kFrame, 168.0);

        if (m_isCover) {
            QPainterPath shape;
            const qreal rl = 4.0, rr = 10.0;
            shape.moveTo(thumb.left() + rl, thumb.top());
            shape.lineTo(thumb.right() - rr, thumb.top());
            shape.quadTo(thumb.right(), thumb.top(), thumb.right(), thumb.top() + rr);
            shape.lineTo(thumb.right(), thumb.bottom() - rr);
            shape.quadTo(thumb.right(), thumb.bottom(), thumb.right() - rr, thumb.bottom());
            shape.lineTo(thumb.left() + rl, thumb.bottom());
            shape.quadTo(thumb.left(), thumb.bottom(), thumb.left(), thumb.bottom() - rl);
            shape.lineTo(thumb.left(), thumb.top() + rl);
            shape.quadTo(thumb.left(), thumb.top(), thumb.left() + rl, thumb.top());
            p.setPen(Qt::NoPen);
            p.setBrush(m_color);
            p.drawPath(shape);
            p.save();
            p.setClipPath(shape);
            libobj::paintCoverDesign(p, thumb, m_color, m_designId);
            p.fillRect(QRectF(thumb.left(), thumb.top(), 8.0, thumb.height()), QColor(0, 0, 0, 44));
            p.fillRect(QRectF(thumb.left() + 8.0, thumb.top(), 1.2, thumb.height()), QColor(255, 255, 255, 36));
            QLinearGradient sheen(thumb.topLeft(), QPointF(thumb.left() + thumb.width() * 0.55, thumb.top() + thumb.height() * 0.3));
            sheen.setColorAt(0.0, QColor(255, 255, 255, 58));
            sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
            p.fillRect(thumb, sheen);
            p.restore();
            p.setPen(QPen(m_c.sep, 0.75));
            p.setBrush(Qt::NoBrush);
            p.drawPath(shape);
        } else if (m_isAdd) {
            p.setPen(QPen(m_c.text2, 1.0, Qt::DashLine));
            p.setBrush(m_hover ? m_c.group : QColor(Qt::transparent));
            p.drawRoundedRect(thumb.adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);
            p.setPen(QPen(m_c.text2, 1.6, Qt::SolidLine, Qt::RoundCap));
            const QPointF c = thumb.center();
            p.drawLine(c - QPointF(12, 0), c + QPointF(12, 0));
            p.drawLine(c - QPointF(0, 12), c + QPointF(0, 12));
        } else {
            QPainterPath clip;
            clip.addRoundedRect(thumb, 6.0, 6.0);
            p.fillPath(clip, m_color);
            p.save();
            p.setClipPath(clip);
            paintPattern(p, thumb, m_tpl, 12.0, isDarkPaper(m_color));
            p.restore();
            p.setPen(QPen(m_c.sep, 0.75));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(thumb.adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);
        }

        if (m_selected) {
            p.setPen(QPen(m_c.accent, 3.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(thumb.adjusted(-4.5, -4.5, 4.5, 4.5), m_isCover ? 12.0 : 9.0, m_isCover ? 12.0 : 9.0);
        }

        p.setFont(nbFont(13, m_selected ? QFont::DemiBold : QFont::Medium));
        p.setPen(m_selected ? m_c.text : m_c.text2);
        p.drawText(QRectF(0, thumb.bottom() + 7.0, width(), 20.0), Qt::AlignHCenter | Qt::AlignVCenter,
                   p.fontMetrics().elidedText(m_label, Qt::ElideRight, width() - 4));
    }

    void enterEvent(QEnterEvent*) override { m_hover = true; update(); }
    void leaveEvent(QEvent*) override { m_hover = false; update(); }
    void mousePressEvent(QMouseEvent* e) override {
        m_held = false;
        if (m_hold && e->button() == Qt::LeftButton) {
            m_pressedAt = e->globalPosition().toPoint();
            m_hold->start();
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (m_hold && (e->globalPosition().toPoint() - m_pressedAt).manhattanLength() > 10)
            m_hold->stop();
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (m_hold)
            m_hold->stop();
        if (e->button() == Qt::LeftButton && !m_held && rect().contains(e->pos()))
            emit clicked();
    }
    void contextMenuEvent(QContextMenuEvent* e) override {
        if (!m_hold)
            return;
        m_hold->stop();
        m_held = true;
        emit menuRequested(e->globalPos());
    }

private:
    void init() {
        setFixedSize((kOptionsW - 28) / 3 + 2 * kFrame, 201);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
    }

    QString m_label;
    QString m_designId;
    BackgroundTemplate m_tpl = BackgroundTemplate::Blank;
    QColor m_color = QColor(QStringLiteral("#8FBCA6"));
    bool m_isCover = true;
    bool m_selected = false;
    bool m_hover = false;
    bool m_isAdd = false;
    bool m_held = false;
    QPoint m_pressedAt;
    QTimer* m_hold = nullptr;
};

// ---------------------------------------------------------------- hoja principal
NewNotebookSheet::NewNotebookSheet(QWidget* parent)
    : GlassSheet(parent) {
    setCardWidth(kCardW);
    setCardHeight(kCardH);
    setBodyMargins(0, 0, 0, 0);
    auto* row = new QHBoxLayout();
    row->setContentsMargins(0, 8, 18, 18);
    row->setSpacing(0);
    bodyLayout()->addLayout(row, 1);

    // ---- izquierda: el cuaderno y su nombre
    auto* left = new QVBoxLayout();
    left->setContentsMargins(6, 0, 6, 0);
    left->setSpacing(0);
    m_stage = new NotebookStage(cardWidget());
    left->addWidget(m_stage, 1);
    m_nameEdit = makeSheetName(QStringLiteral("Nombre del cuaderno"), cardWidget());
    m_nameEdit->setMaximumWidth(300);
    left->addWidget(m_nameEdit, 0, Qt::AlignHCenter);
    m_nameEdit->setMinimumWidth(300);
    left->addSpacing(73);
    row->addLayout(left, 1);
    connect(m_nameEdit, &QLineEdit::returnPressed, this, [this] { onConfirmed(); });

    // ---- derecha: Portada | Hoja y las filas comunes
    QVBoxLayout* col = nullptr;
    auto* scroll = makeSheetScroll(kOptionsW, cardWidget(), &col);
    row->addWidget(scroll);
    // Las muestras de las galerías llevan un marco que sobresale kFrame del dibujo.
    scroll->setFixedWidth(kOptionsW + 2 * kFrame + 7);
    scroll->widget()->setMaximumWidth(kOptionsW + 2 * kFrame);

    const auto block = [&] {
        auto* w = new QWidget;
        auto* c = new QVBoxLayout(w);
        c->setContentsMargins(kFrame, 0, kFrame, 0);
        c->setSpacing(0);
        w->setFixedWidth(kOptionsW + 2 * kFrame);
        col->addWidget(w);
        return c;
    };

    m_tabs = new SegControl({QStringLiteral("Portada"), QStringLiteral("Hoja")});
    m_tabs->setFixedHeight(40);
    block()->addWidget(m_tabs);
    connect(m_tabs, &SegControl::picked, this, [this](int i) { showTab(i, true); });

    QVBoxLayout* cover = block();
    m_coverBlock = cover->parentWidget();
    cover->addWidget(makeSheetLabel(QStringLiteral("Color"), m_coverBlock));
    m_coverDots = new ColorDots(m_coverBlock);
    m_coverDots->setColors(coverColors(), coverColorNames());
    cover->addWidget(m_coverDots);
    connect(m_coverDots, &ColorDots::picked, this, [this](int i) {
        m_spec.cover.colorIndex = i;
        refreshState();
    });
    cover->addWidget(makeSheetLabel(QStringLiteral("Símbolo"), m_coverBlock));
    QStringList symbols;
    for (int i = 0; i < symbolNames().size(); ++i)
        symbols.append(coverSymbol(i));
    m_symbols = new SymbolDots(symbols, int(symbols.size()), kOptionsW, m_coverBlock);
    cover->addWidget(m_symbols);
    connect(m_symbols, &SymbolDots::picked, this, [this](int i) {
        m_spec.cover.iconIndex = i;
        m_spec.cover.designId.clear();
        refreshState();
    });

    cover->addWidget(makeSheetLabel(QStringLiteral("Diseño"), m_coverBlock));
    m_galleryRow = new FormGroup(m_coverBlock);
    m_galleryRow->addRow(QStringLiteral("Portadas"));
    cover->addWidget(m_galleryRow);
    connect(m_galleryRow, &FormGroup::rowClicked, this, [this] { showCoverGallery(true); });

    auto* gallery = new QVBoxLayout;
    gallery->setContentsMargins(0, 0, 0, 0);
    gallery->setSpacing(7);
    m_gallery = new QWidget;
    m_gallery->setLayout(gallery);
    m_gallery->setFixedWidth(kOptionsW + 2 * kFrame);
    col->addWidget(m_gallery);
    m_galleryHead = new GalleryHeader(QStringLiteral("Portadas"), m_gallery);
    gallery->addWidget(m_galleryHead);
    connect(m_galleryHead, &GalleryHeader::backClicked, this, [this] { showCoverGallery(false); });
    auto* tiles = new QGridLayout;
    tiles->setContentsMargins(0, 0, 0, 0);
    tiles->setHorizontalSpacing(0);
    tiles->setVerticalSpacing(9);
    gallery->addLayout(tiles);
    m_coverGrid = tiles;
    m_gallery->hide();

    QVBoxLayout* page = block();
    m_pageBlock = page->parentWidget();
    m_rows = new FormGroup;
    m_rows->addRow(QStringLiteral("Tamaño"));
    m_orient = new SegControl({QStringLiteral("Vertical"), QStringLiteral("Horizontal")});
    m_rows->addRow(QStringLiteral("Orientación"), m_orient, 258);
    if (tabletUi()) { // en el PC van en Portada, más abajo
        page->addSpacing(18);
        page->addWidget(m_rows);
    }
    page->addWidget(makeSheetLabel(QStringLiteral("Papel"), m_pageBlock));
    m_paperDots = new ColorDots(m_pageBlock);
    m_paperDots->setColors(quickPaperColors(), quickPaperNames());
    page->addWidget(m_paperDots);
    connect(m_paperDots, &ColorDots::picked, this, [this](int i) {
        closePopovers();
        applyPaperColor(quickPaperColors().at(i));
    });
    page->addWidget(makeSheetLabel(QStringLiteral("Trama"), m_pageBlock));
    m_templates = new TemplateTiles(kOptionsW, m_pageBlock);
    page->addWidget(m_templates);
    connect(m_templates, &TemplateTiles::picked, this, [this](BackgroundTemplate tpl) {
        m_spec.tpl = tpl;
        refreshState();
    });
    page->addSpacing(16);
    m_tplRow = new FormGroup(m_pageBlock);
    m_tplRow->addRow(QStringLiteral("Plantillas"));
    page->addWidget(m_tplRow);
    connect(m_tplRow, &FormGroup::rowClicked, this, [this] { showTemplateGallery(true); });
    page->addWidget(makeSheetLabel(tabletUi() ? QStringLiteral("Separación") : QStringLiteral("Tamaño de la trama"), m_pageBlock));
    m_spacing = new SegControl({QStringLiteral("4 mm"), QStringLiteral("5 mm"), QStringLiteral("7 mm"),
                                QStringLiteral("10 mm")}, m_pageBlock);
    page->addWidget(m_spacing);
    connect(m_spacing, &SegControl::picked, this, [this](int i) {
        m_spec.templateScale = kSpacingScales[i];
        refreshState();
    });

    auto* tplGallery = new QVBoxLayout;
    tplGallery->setContentsMargins(0, 0, 0, 0);
    tplGallery->setSpacing(7);
    m_tplGallery = new QWidget;
    m_tplGallery->setLayout(tplGallery);
    m_tplGallery->setFixedWidth(kOptionsW + 2 * kFrame);
    col->addWidget(m_tplGallery);
    m_tplGalleryHead = new GalleryHeader(QStringLiteral("Plantillas"), m_tplGallery);
    tplGallery->addWidget(m_tplGalleryHead);
    connect(m_tplGalleryHead, &GalleryHeader::backClicked, this, [this] { showTemplateGallery(false); });
    const auto grid = [&] {
        auto* g = new QGridLayout;
        g->setContentsMargins(0, 0, 0, 0);
        g->setHorizontalSpacing(0);
        g->setVerticalSpacing(9);
        g->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        tplGallery->addLayout(g);
        return g;
    };
    tplGallery->addWidget(makeSheetLabel(QStringLiteral("Mías"), m_tplGallery));
    m_mineGrid = grid();
    tplGallery->addWidget(makeSheetLabel(QStringLiteral("De Finily"), m_tplGallery));
    QGridLayout* tplGrid = grid();
    const auto& specTpls = specialTemplates();
    for (int i = 0; i < specTpls.size(); ++i) {
        const BackgroundTemplate tpl = specTpls.at(i).tpl;
        auto* tile = new GalleryTile(QString::fromUtf8(specTpls.at(i).label), tpl, m_tplGallery);
        m_tplTiles.append(tile);
        tplGrid->addWidget(tile, i / 3, i % 3);
        connect(tile, &GalleryTile::clicked, this, [this, tpl] {
            m_spec.tpl = tpl;
            refreshState();
        });
    }
    m_tplGallery->hide();

    // Solo en la pestaña Portada: dónde se guarda y, en el PC, las medidas.
    auto* rows = block();
    m_rowsBlock = rows->parentWidget();
    rows->addSpacing(18);
    if (!tabletUi()) {
        rows->addWidget(m_rows);
        rows->addSpacing(18);
    }
    m_place = new FormGroup;
    m_place->addRow(QStringLiteral("Carpeta"));
    m_place->addRow(QStringLiteral("Etiqueta"));
    rows->addWidget(m_place);
    col->addStretch(1);
    connect(m_orient, &SegControl::picked, this, [this](int i) { setLandscapeOrientation(i == 1); });
    connect(m_rows, &FormGroup::rowClicked, this, &NewNotebookSheet::openRow);
    connect(m_place, &FormGroup::rowClicked, this, [this](int row) { openRow(row + 2); });

    // Popovers hermanos en HomeScreen (evita Qt::Popup).
    m_formatPop = new FormatPopover(parent);
    connect(m_formatPop, &FormatPopover::picked, this, &NewNotebookSheet::selectBaseFormat);

    m_colorPop = new BoardColorPopover(parent);
    connect(m_colorPop, &BoardColorPopover::colorChanged, this, &NewNotebookSheet::applyPaperColor);
    connect(m_paperDots, &ColorDots::moreClicked, this, [this] {
        closePopovers();
        m_colorPop->openAt(m_paperDots->moreRectIn(parentWidget()),
                           effectiveThemeConfig(m_spec.theme, m_spec.customBackground).background, isDarkMode());
    });

    m_locPop = new LocationPopover(parent);
    connect(m_locPop, &LocationPopover::picked, this, [this](const QString& rel) {
        m_spec.folderRelativePath = rel;
        refreshState();
    });

    m_tagPop = new TagPickPopover(parent);
    connect(m_tagPop, &TagPickPopover::selectionChanged, this, [this](const QStringList& ids) {
        m_spec.tagIds = ids;
        refreshState();
    });
    connect(m_tagPop, &TagPickPopover::newTagRequested, this, &NewNotebookSheet::tagCreateRequested);
}

void NewNotebookSheet::openRow(int row) {
    const bool wasOpen = (row == 0 && m_formatPop->isVisible() && !m_formatPop->isClosing())
        || (row == 2 && m_locPop->isVisible() && !m_locPop->isClosing())
        || (row == 3 && m_tagPop->isVisible() && !m_tagPop->isClosing());
    closePopovers();
    if (wasOpen || !parentWidget())
        return;
    const QRect anchor = row < 2 ? m_rows->rowRectIn(parentWidget(), row) : m_place->rowRectIn(parentWidget(), row - 2);
    if (row == 0) {
        m_formatPop->popup(anchor, baseFormatIndex(m_spec.format), m_landscape);
    } else if (row == 2) {
        m_locPop->setEntries(locationEntries(m_folders, QStringLiteral("Ninguna")));
        m_locPop->setCurrent(m_spec.folderRelativePath);
        m_locPop->popup(anchor);
    } else if (row == 3) {
        m_tagPop->setTags(m_tags);
        m_tagPop->setSelectedTags(m_spec.tagIds);
        m_tagPop->popup(anchor);
    }
}

void NewNotebookSheet::showCoverGallery(bool open) {
    m_tplGallery->hide();
    m_pageBlock->hide();
    m_coverBlock->setVisible(!open);
    m_gallery->setVisible(open);
    m_tabs->setVisible(!open && !m_editCoverOnly);
    m_rowsBlock->setVisible(!open && !m_editCoverOnly);
    m_stage->setOpen(false, true);
    if (open)
        refreshState();
}

void NewNotebookSheet::showTemplateGallery(bool open) {
    m_gallery->hide();
    m_coverBlock->hide();
    m_pageBlock->setVisible(!open);
    if (open)
        rebuildOwnTemplates();
    m_tplGallery->setVisible(open);
    m_tabs->setVisible(!open && !m_editCoverOnly);
    m_rowsBlock->hide();
    m_stage->setOpen(true, true);
    if (open)
        refreshState();
}

void NewNotebookSheet::rebuildOwnTemplates() {
    while (QLayoutItem* item = m_mineGrid->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    m_mineTiles.clear();
    auto* add = new GalleryTile(GalleryTile::AddTag{}, m_tplGallery);
    add->setDark(m_isDark);
    add->show();
    m_mineGrid->addWidget(add, 0, 0);
    connect(add, &GalleryTile::clicked, this, &NewNotebookSheet::addOwnTemplate);
    int i = 1;
    for (const UserTemplate& own : userTemplates()) {
        const BackgroundTemplate tpl = own.tpl;
        auto* tile = new GalleryTile(own.name, tpl, m_tplGallery);
        tile->setDark(m_isDark);
        tile->enableMenu();
        tile->show();
        m_mineTiles.append({tpl, tile});
        m_mineGrid->addWidget(tile, i / 3, i % 3);
        ++i;
        connect(tile, &GalleryTile::clicked, this, [this, tpl] { selectOwnTemplate(tpl); });
        connect(tile, &GalleryTile::menuRequested, this, [this, tpl](const QPoint& globalPos) {
            if (!m_menu)
                m_menu = new HomeMenu(parentWidget());
            m_menu->applyTheme(m_isDark);
            m_menu->popup(parentWidget()->mapFromGlobal(globalPos),
                          {HomeMenuItem::act(QStringLiteral("trash"), QStringLiteral("Eliminar"),
                                             [this, tpl] { removeOwnTemplate(tpl); })},
                          200);
            m_menu->raise();
            m_menu->setFocus();
        });
    }
}

void NewNotebookSheet::selectOwnTemplate(BackgroundTemplate tpl) {
    m_spec.tpl = tpl;
    // La hoja propia suele ser blanca: con papel oscuro, la tinta blanca no se vería sobre ella.
    if (isDarkPaper(effectiveThemeConfig(m_spec.theme, m_spec.customBackground).background))
        applyPaperColor(quickPaperColors().at(0));
    else
        refreshState();
}

void NewNotebookSheet::addOwnTemplate() {
    const QString path = files::open(
        window(), QStringLiteral("Añadir plantilla"),
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
        QStringLiteral("Imágenes y PDF (*.png *.jpg *.jpeg *.webp *.bmp *.svg *.pdf)"));
    if (path.isEmpty())
        return;
    const auto tpl = addUserTemplate(path);
    if (!tpl) {
        if (!m_toast)
            m_toast = new Toast(parentWidget()); // la hoja se abre en Inicio y en el editor
        m_toast->applyTheme(m_isDark);
        m_toast->setArea(parentWidget()->rect());
        m_toast->showMessage(QStringLiteral("No se pudo leer ese archivo"), {}, {}, QStringLiteral("alert"));
        m_toast->raise();
        return;
    }
    rebuildOwnTemplates();
    selectOwnTemplate(*tpl);
}

void NewNotebookSheet::removeOwnTemplate(BackgroundTemplate tpl) {
    if (!removeUserTemplate(tpl))
        return;
    if (m_spec.tpl == tpl)
        m_spec.tpl = BackgroundTemplate::Blank;
    rebuildOwnTemplates();
    refreshState();
}

void NewNotebookSheet::showTab(int tab, bool animated) {
    closePopovers();
    m_gallery->hide();
    m_tplGallery->hide();
    m_tabs->setVisible(!m_editCoverOnly);
    m_rowsBlock->setVisible(tab == 0 && !m_editCoverOnly);
    m_tabs->setCurrent(tab, animated);
    m_coverBlock->setVisible(tab == 0);
    m_pageBlock->setVisible(tab == 1);
    m_stage->setOpen(tab == 1, animated);
}

void NewNotebookSheet::setFolders(const QVector<FolderMeta>& folders) {
    m_folders = folders;
}

void NewNotebookSheet::setTags(const QVector<TagInfo>& tags) {
    m_tags = tags;
    m_tagPop->setTags(tags);
    refreshState();
}

void NewNotebookSheet::closePopovers(bool immediate) {
    if (immediate) {
        for (QWidget* w : {static_cast<QWidget*>(m_formatPop), static_cast<QWidget*>(m_colorPop),
                           static_cast<QWidget*>(m_locPop), static_cast<QWidget*>(m_tagPop)})
            w->hide();
        if (m_menu)
            m_menu->hide();
        return;
    }
    if (m_menu)
        m_menu->closeMenu();
    m_formatPop->closePopover();
    m_colorPop->hide();
    m_locPop->closePopover();
    m_tagPop->closePopover();
}

void NewNotebookSheet::onClosing() {
    closePopovers(false);
}

void NewNotebookSheet::hideEvent(QHideEvent* event) {
    closePopovers(true);
    GlassSheet::hideEvent(event);
}

void NewNotebookSheet::applyDark(bool dark) {
    m_formatPop->setDark(dark);
    m_colorPop->setDark(dark);
    m_locPop->setDark(dark);
    m_tagPop->setDark(dark);
    m_isDark = dark;
}

void NewNotebookSheet::applyPaperColor(const QColor& color) {
    if (!color.isValid())
        return;
    m_spec.customBackground = color;
    m_spec.theme = themeForPaper(color);
    refreshState();
}

void NewNotebookSheet::selectBaseFormat(int baseIndex) {
    m_spec.format = resolvePageFormat(baseIndex, m_landscape);
    refreshState();
}

void NewNotebookSheet::setLandscapeOrientation(bool landscape) {
    m_landscape = landscape;
    m_spec.format = resolvePageFormat(baseFormatIndex(m_spec.format), landscape);
    refreshState();
}

void NewNotebookSheet::openCreate(const QString& folderRelativePath, const HomePalette& pal, bool dark) {
    m_editCoverOnly = false;
    // En la tableta la hoja llena la pantalla tal como la tienes: acostada o de pie.
    m_landscape = tabletUi() && window()->width() > window()->height();
    m_editFilePath.clear();
    m_spec = NewDocumentSpec{};
    m_spec.kind = DocumentKind::Notebook;
    m_spec.format = !tabletUi() ? PageFormat::A4 : m_landscape ? PageFormat::Tablet : PageFormat::TabletPortrait;
    m_spec.customBackground = quickPaperColors().at(0);
    m_spec.theme = themeForPaper(m_spec.customBackground);
    m_spec.tpl = BackgroundTemplate::Grid;
    m_spec.templateScale = 1.0;
    m_spec.cover = CoverStyle{2, 0, {}};
    m_spec.folderRelativePath = folderRelativePath;

    configureHeader(QStringLiteral("Nuevo cuaderno"), QStringLiteral("Crear"));
    m_nameEdit->clear();
    m_nameEdit->setPlaceholderText(nextUntitledName(QStringLiteral("Cuaderno")));
    present(pal, dark);
}

void NewNotebookSheet::openEditCover(const NotebookMeta& meta, const HomePalette& pal, bool dark) {
    m_editCoverOnly = true;
    m_editFilePath = meta.path;
    m_spec = NewDocumentSpec{};
    m_spec.theme = meta.theme;
    m_spec.customBackground = meta.customBackground;
    m_spec.tpl = meta.tpl;
    m_spec.format = meta.pageFormat;
    m_landscape = isFormatLandscape(meta.pageFormat);
    m_spec.templateScale = meta.templateScale;
    m_spec.cover = CoverStyle{std::clamp(meta.coverColorIndex, 0, LibraryStore::kCoverColorCount - 1),
                              std::clamp(meta.coverIconIndex, 0, 7),
                              meta.coverDesign};

    configureHeader(QStringLiteral("Cambiar portada"), QStringLiteral("Guardar"));
    m_nameEdit->setText(QFileInfo(meta.path).completeBaseName());
    present(pal, dark);
}

// Deja todo listo antes de abrir: la hoja entra como una foto ya terminada.
void NewNotebookSheet::present(const HomePalette& pal, bool dark) {
    applyDark(dark);
    setCardHeight(m_editCoverOnly ? 540 : kCardH);
    m_tabs->setVisible(!m_editCoverOnly);
    m_rowsBlock->setVisible(!m_editCoverOnly);
    m_nameEdit->setEnabled(!m_editCoverOnly);
    showCoverGallery(false);
    showTab(0, false);
    refreshState();
    openSheet(pal, dark);
}

// Una por diseño; las de la Tienda pueden haber cambiado desde la última vez.
void NewNotebookSheet::syncCoverTiles() {
    const auto designs = libobj::coverDesigns();
    const bool same = designs.size() == m_coverTiles.size()
        && std::equal(designs.cbegin(), designs.cend(), m_coverTiles.cbegin(),
                      [](const libobj::CoverDesignInfo& d, const GalleryTile* t) { return d.id == t->designId(); });
    if (same)
        return;
    for (GalleryTile* old : std::as_const(m_coverTiles)) {
        m_coverGrid->removeWidget(old);
        old->hide();
        old->deleteLater();
    }
    m_coverTiles.clear();
    for (int i = 0; i < designs.size(); ++i) {
        const QString designId = designs.at(i).id;
        auto* tile = new GalleryTile(designs.at(i).label, designId, m_gallery);
        tile->setDark(m_isDark);
        m_coverTiles.append(tile);
        m_coverGrid->addWidget(tile, i / 3, i % 3);
        tile->show();
        connect(tile, &GalleryTile::clicked, this, [this, designId] {
            m_spec.cover.designId = designId;
            if (!designId.isEmpty())
                m_spec.cover.iconIndex = 0;
            refreshState();
        });
    }
}

void NewNotebookSheet::refreshState() {
    const int colIdx = std::clamp(m_spec.cover.colorIndex, 0, LibraryStore::kCoverColorCount - 1);
    m_coverDots->setCurrent(colIdx);
    m_symbols->setCurrent(std::clamp(m_spec.cover.iconIndex, 0, 7));

    m_galleryRow->setValue(0, libobj::coverDesignLabel(m_spec.cover.designId));
    const QColor coverCol = coverColors().at(colIdx);
    syncCoverTiles();
    for (GalleryTile* tile : std::as_const(m_coverTiles)) {
        tile->setCoverColor(coverCol);
        tile->setSelected(m_spec.cover.designId == tile->designId());
    }

    const QColor paper = effectiveThemeConfig(m_spec.theme, m_spec.customBackground).background;
    m_tplRow->setValue(0, specialTemplateLabel(m_spec.tpl));
    const auto& specTpls = specialTemplates();
    for (int i = 0; i < m_tplTiles.size() && i < specTpls.size(); ++i) {
        m_tplTiles[i]->setCoverColor(paper);
        const bool isSpecial = m_spec.tpl != BackgroundTemplate::Blank && m_spec.tpl != BackgroundTemplate::Grid
            && m_spec.tpl != BackgroundTemplate::Dots && m_spec.tpl != BackgroundTemplate::Ruled;
        m_tplTiles[i]->setSelected(i == 0 ? !isSpecial : m_spec.tpl == specTpls.at(i).tpl);
    }
    int quick = -1;
    for (int i = 0; i < quickPaperColors().size(); ++i)
        if (quickPaperColors().at(i).rgb() == paper.rgb())
            quick = i;
    for (const auto& [tpl, tile] : std::as_const(m_mineTiles)) {
        tile->setCoverColor(paper);
        tile->setSelected(m_spec.tpl == tpl);
    }
    m_paperDots->setMore(true, quick < 0 ? paper : QColor());
    m_paperDots->setCurrent(quick);
    m_templates->setPaper(paper);
    m_templates->setCurrent(isPageTemplate(m_spec.tpl) ? BackgroundTemplate::Blank : m_spec.tpl);

    int spacing = 1;
    for (int i = 0; i < 4; ++i)
        if (std::abs(m_spec.templateScale - kSpacingScales[i]) < std::abs(m_spec.templateScale - kSpacingScales[spacing]))
            spacing = i;
    m_spacing->setCurrent(spacing);
    m_spacing->setActive(m_spec.tpl != BackgroundTemplate::Blank && !isPageTemplate(m_spec.tpl));

    m_rows->setValue(0, baseFormatTitle(baseFormatIndex(m_spec.format)));
    m_orient->setActive(formatSupportsOrientation(m_spec.format));
    m_orient->setCurrent(m_spec.format == PageFormat::Slide16x9 || (m_landscape && m_spec.format != PageFormat::Square) ? 1 : 0);
    m_place->setValue(0, m_spec.folderRelativePath.isEmpty() ? QStringLiteral("Ninguna")
                                                            : m_spec.folderRelativePath.section(QLatin1Char('/'), -1));
    m_place->setValue(1, tagSummary(m_tags, m_spec.tagIds));
    m_stage->setState(m_spec, m_isDark);
}

void NewNotebookSheet::onConfirmed() {
    if (m_editCoverOnly) {
        const QString path = m_editFilePath;
        const CoverStyle style = m_spec.cover;
        closeSheet(true);
        emit coverEditSubmitted(path, style);
        return;
    }
    const QString clean = LibraryStore::sanitizeBaseName(m_nameEdit->text());
    m_spec.title = clean.isEmpty() ? m_nameEdit->placeholderText() : clean;
    closeSheet(true);
    emit notebookSubmitted(m_spec);
}

} // namespace finily

#include "NewNotebookSheet.moc"
