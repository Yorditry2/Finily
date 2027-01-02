#include "ui/editor/EditorToolPanels.h"

#include "core/ShapeProtocols.h"
#include "core/UsageRank.h"
#include "core/Utils.h"
#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace finily {

// ---------------- 7. EditorShapesPanel ----------------

namespace {

// Familias que entiende applyFamilyVariantToCanvas.
enum Family { Lines, Circles, Triangles, Quads, Polygons, Solids, Extras };

struct Figure {
    const char* name;
    const char* icon;
    int family;
    int variant;
};
constexpr int kFigureCols = 3, kQuickCount = 6;
const QString kQuickFiguresKey = QStringLiteral("shapes/quick");
constexpr Figure kFigures[] = {
    {"Línea", "shp-line", Lines, 0}, {"Flecha", "shp-arrow", Lines, 1}, {"Triángulo", "shp-scalene", Triangles, 0},
    {"Triángulo recto", "shp-right", Triangles, 2}, {"Rectángulo", "shp-rect", Quads, 0}, {"Círculo", "shp-circle", Circles, 0},
    {"Elipse", "shp-ellipse", Circles, 3}, {"Sector", "shp-sector", Circles, 2}, {"Rombo", "shp-rhombus", Quads, 2},
    {"Trapecio", "shp-trapezoid", Quads, 4}, {"Romboide", "shp-parallelogram", Quads, 3}, {"Pentágono", "shp-pentagon", Polygons, 5},
    {"Hexágono", "shp-hexagon", Polygons, 6}, {"Octógono", "shp-octagon", Polygons, 8}, {"Trapecio recto", "shp-right-trapezoid", Quads, 5},
    {"Cometa", "shp-kite", Quads, 7}, {"Estrella", "shp-star", Polygons, CanvasWidget::kStarSides}, {"Flecha doble", "shp-double-arrow", Lines, 2},
    {"Ejes", "shp-axes", Extras, 0}, {"Cuadrado", "shp-square", Quads, 1}, {"Equilátero", "shp-equilateral", Triangles, 3},
    {"Isósceles", "shp-triangle", Triangles, 1}, {"Heptágono", "shp-heptagon", Polygons, 7}, {"Cota", "shp-dimension", Lines, 3},
    // Sólidos
    {"Cubo", "shp-cube", Solids, 0}, {"Prisma", "shp-prism", Solids, 1}, {"Pirámide", "shp-pyramid", Solids, 5},
    {"Tetraedro", "shp-tetrahedron", Solids, 6}, {"Cono", "shp-cone", Solids, 3}, {"Cilindro", "shp-cylinder", Solids, 2},
    {"Esfera", "shp-sphere", Solids, 4}, {"Octaedro", "shp-octahedron", Solids, 7}, {"Caja", "shp-box", Solids, 11},
    {"Tronco de cono", "shp-frustum-cone", Solids, 8}, {"Tronco de pirámide", "shp-frustum-pyramid", Solids, 9},
    {"Semiesfera", "shp-hemisphere", Solids, 10},
};

} // namespace

// Las figuras, en tarjetas con su nombre.
class FigureList : public EditorScrollView {
public:
    explicit FigureList(QWidget* parent) : EditorScrollView(parent) {}

    std::function<void(int figure)> picked;

    void setQuick(const QVector<int>& quick) {
        m_quick = quick;
        relayout();
    }
    void setCurrent(int figure) {
        m_current = figure;
        update();
    }
    // Baja hasta una figura de su apartado; devuelve dónde quedó su centro.
    QPointF bringIntoView(int figure) {
        const auto it = std::find_if(m_cards.crbegin(), m_cards.crend(), [figure](const Card& c) { return c.figure == figure; });
        scrollTo(it->rect.center().y() - height() * 0.5, false);
        return it->rect.center() - QPointF(0.0, offset());
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        relayout();
        EditorScrollView::resizeEvent(event);
    }
    void paintContent(QPainter& p, const QRectF& visible) override {
        p.setFont(editorFont(13.0, QFont::DemiBold));
        p.setPen(m_pal.text2);
        for (const auto& [y, title] : std::as_const(m_titles))
            p.drawText(QRectF(kSide + 6.0, y, width() - 2.0 * kSide, 18.0), Qt::AlignLeft | Qt::AlignVCenter, title);
        for (int i = 0; i < m_cards.size(); ++i) {
            const auto& [r, figure] = m_cards.at(i);
            if (!r.intersects(visible))
                continue;
            const bool quick = i < m_quick.size();
            const bool on = !quick && figure == m_current;
            p.setPen(on ? QPen(m_pal.accent, 2.0) : QPen(Qt::NoPen));
            p.setBrush(m_pal.card);
            p.drawRoundedRect(on ? r.adjusted(1.0, 1.0, -1.0, -1.0) : r, 14.0, 14.0);
            if (i == m_hover) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.hover);
                p.drawRoundedRect(r, 14.0, 14.0);
            }
            if (quick) {
                paintUiIcon(&p, QRectF(r.center() - QPointF(12, 12), QSizeF(24, 24)), QLatin1String(kFigures[figure].icon),
                            m_pal.text, QStringLiteral("editor"));
                continue;
            }
            paintUiIcon(&p, QRectF(r.center().x() - 14.0, r.top() + 7.0, 28.0, 28.0), QLatin1String(kFigures[figure].icon),
                        m_pal.text, QStringLiteral("editor"));
            p.setFont(editorFont(12.0, QFont::Medium));
            p.setPen(on ? m_pal.text : m_pal.text2);
            p.drawText(QRectF(r.left() + 2.0, r.top() + 34.0, r.width() - 4.0, 32.0),
                       Qt::AlignCenter | Qt::TextWordWrap, QString::fromUtf8(kFigures[figure].name));
        }
    }
    int itemAt(const QPointF& pos) const override {
        for (int i = 0; i < m_cards.size(); ++i)
            if (m_cards.at(i).rect.contains(pos))
                return i;
        return -1;
    }
    void itemTapped(int i) override { picked(m_cards.at(i).figure); }

private:
    struct Card {
        QRectF rect;
        int figure;
    };
    void relayout() {
        m_cards.clear();
        m_titles.clear();
        const qreal w = (width() - 2.0 * kSide - (kFigureCols - 1) * kGap) / kFigureCols;
        qreal y = 4.0;
        const auto section = [&](const QString& title, const QVector<int>& figures) {
            m_titles.append({y, title});
            y += 26.0;
            for (int i = 0; i < figures.size(); ++i)
                m_cards.append({QRectF(kSide + (i % kFigureCols) * (w + kGap), y + (i / kFigureCols) * (kCardH + kGap), w, kCardH), figures.at(i)});
            y += (figures.size() + kFigureCols - 1) / kFigureCols * (kCardH + kGap) + 10.0;
        };
        QVector<int> flat, lines, solids;
        for (int i = 0; i < EditorShapesPanel::figureCount(); ++i)
            (kFigures[i].family == Solids ? solids : kFigures[i].family == Lines || kFigures[i].family == Extras ? lines : flat).append(i);
        // Los accesos rápidos ocupan una sola fila. El catálogo conserva el orden por familia.
        m_titles.append({y, QObject::tr("Frecuentes")});
        y += 26.0;
        const qreal cell = (width() - 2 * kSide - (kQuickCount - 1) * kGap) / kQuickCount;
        for (int i = 0; i < m_quick.size(); ++i)
            m_cards.append({QRectF(kSide + i * (cell + kGap), y, cell, 44), m_quick.at(i)});
        y += 60;
        std::stable_sort(flat.begin(), flat.end(), [](int a, int b) {
            const Figure& left = kFigures[a];
            const Figure& right = kFigures[b];
            if (left.family != right.family)
                return left.family < right.family;
            return left.variant < right.variant;
        });
        section(QObject::tr("Planas"), flat);
        section(QObject::tr("Líneas y ejes"), lines);
        section(QObject::tr("Cuerpos"), solids);
        setContentHeight(y);
    }

    static constexpr qreal kSide = 14.0, kGap = 8.0, kCardH = 68.0;
    QVector<int> m_quick;
    QVector<Card> m_cards;
    QVector<QPair<qreal, QString>> m_titles;
    int m_current = -1;
};

EditorShapesPanel::EditorShapesPanel(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas) {
    setGrouped(true);
    setCornerRadius(tokens::radius::Window);
    hide();
    m_close = new EditorIconButton(QStringLiteral("x"), QStringLiteral("ui"), this);
    m_close->setFixedSize(38, 38);
    connect(m_close, &EditorIconButton::clicked, this, &EditorShapesPanel::shapeCommitted);
    m_list = new FigureList(this);
    m_list->picked = [this](int figure) {
        useFigure(figure);
        emit shapeCommitted();
    };
    for (const QString& icon : readAppSetting(kQuickFiguresKey).toStringList())
        for (int i = 0; i < figureCount(); ++i)
            if (icon == QLatin1String(kFigures[i].icon) && !m_quick.contains(i))
                m_quick.append(i);
    if (m_quick.size() != kQuickCount)
        m_quick = {0, 1, 2, 4, 5, 24}; // línea, flecha, triángulo, rectángulo, círculo y cubo
    m_list->setQuick(m_quick);
    syncFromCanvas();
}

QString EditorShapesPanel::figureName(int figure) {
    return QString::fromUtf8(kFigures[figure].name);
}

QString EditorShapesPanel::figureIcon(int figure) {
    return QString::fromLatin1(kFigures[figure].icon);
}

void EditorShapesPanel::useFigure(int figure) {
    remember(figure); // antes de aplicarla: al avisar el lienzo, la barra ya la tiene
    applyFamilyVariantToCanvas(kFigures[figure].family, kFigures[figure].variant);
}

void EditorShapesPanel::remember(int figure) {
    const QVariantMap counts = countUse(kQuickFiguresKey, figureIcon(figure));
    const int least = leastUsed(counts);
    if (!m_quick.contains(figure)
        && useCount(counts, figureIcon(figure)) > useCount(counts, figureIcon(m_quick.at(least)))) {
        m_quick[least] = figure;
        QStringList icons;
        for (int i : std::as_const(m_quick))
            icons << figureIcon(i);
        writeAppSetting(kQuickFiguresKey, icons);
        m_list->setQuick(m_quick);
    }
}

// Sitio de la menos usada de la barra; si empatan, la de más a la derecha.
int EditorShapesPanel::leastUsed(const QVariantMap& counts) const {
    int least = int(m_quick.size()) - 1;
    for (int i = least - 1; i >= 0; --i)
        if (useCount(counts, figureIcon(m_quick.at(i))) < useCount(counts, figureIcon(m_quick.at(least))))
            least = i;
    return least;
}

QVector<int> EditorShapesPanel::quickFiguresWith(int figure) const {
    QVector<int> quick = m_quick;
    if (figure >= 0 && !quick.contains(figure))
        quick[leastUsed(useCounts(kQuickFiguresKey))] = figure;
    return quick;
}

int EditorShapesPanel::figureCount() {
    return int(std::size(kFigures));
}

QPointF EditorShapesPanel::showFigure(int figure) {
    return m_list->pos() + m_list->bringIntoView(figure);
}

void EditorShapesPanel::prepareToOpen() {
    m_list->scrollTo(0.0, false);
    syncFromCanvas();
}

void EditorShapesPanel::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_close->applyEditorTheme(dark);
    m_list->applyEditorTheme(dark);
}

void EditorShapesPanel::resizeEvent(QResizeEvent* event) {
    EditorGlassCard::resizeEvent(event);
    m_close->move(width() - 50, 14);
    m_list->setGeometry(1, 62, width() - 2, std::max(1, height() - 63));
}

void EditorShapesPanel::applyFamilyVariantToCanvas(int family, int varVal) {
    if (!m_canvas)
        return;
    // Cada ajuste avisa por separado: hasta terminar, el lienzo está a medio cambiar.
    m_applying = true;
    m_canvas->setTool(ToolType::Shape);
    m_canvas->setCongruenceMarkSpec(QString());
    if (family == Lines) {
        // Línea: 0 Sin punta, 1 Flecha, 2 Doble flecha, 3 Cota
        m_canvas->setShapeKind(ShapeKind::Line);
        if (varVal == 0) {
            m_canvas->setLineEnding(LineEnding::None);
            if (m_canvas->linePattern() == LinePattern::Dimension)
                m_canvas->setLinePattern(LinePattern::Solid);
        } else if (varVal == 1) {
            m_canvas->setLineEnding(LineEnding::Arrow);
            if (m_canvas->linePattern() == LinePattern::Dimension)
                m_canvas->setLinePattern(LinePattern::Solid);
        } else if (varVal == 2) {
            m_canvas->setLineEnding(LineEnding::DoubleArrow);
            if (m_canvas->linePattern() == LinePattern::Dimension)
                m_canvas->setLinePattern(LinePattern::Solid);
        } else {
            m_canvas->setLineEnding(LineEnding::DoubleArrow);
            m_canvas->setLinePattern(LinePattern::Dimension);
        }
    } else if (family == Circles) {
        m_canvas->setShapeKind(varVal == 3 ? ShapeKind::Ellipse : varVal == 2 ? ShapeKind::Sector : ShapeKind::Circle);
    } else if (family == Triangles) {
        m_canvas->setShapeKind(ShapeKind::Triangle);
        m_canvas->setTriangleVariant(varVal);
    } else if (family == Quads) {
        if (varVal == 0) {
            m_canvas->setShapeKind(ShapeKind::Rectangle);
            m_canvas->setQuadVariant(0);
        } else {
            m_canvas->setShapeKind(ShapeKind::Polyline);
            m_canvas->setQuadVariant(varVal);
        }
    } else if (family == Polygons) {
        m_canvas->setQuadVariant(0);
        m_canvas->setShapeKind(ShapeKind::Polyline);
        m_canvas->setPolygonSides(varVal);
    } else if (family == Extras) {
        m_canvas->setShapeKind(ShapeKind::Axes);
    } else {
        m_canvas->setShapeKind(ShapeKind::Solid3D);
        m_canvas->setSolidKind(varVal);
    }
    m_applying = false;
    syncFromCanvas();
}

void EditorShapesPanel::syncFromCanvas() {
    if (!m_canvas || m_applying)
        return;
    m_list->setCurrent(figureOf(m_canvas));
}

int EditorShapesPanel::figureOf(const CanvasWidget* canvas) {
    int family = -1, variant = 0;
    switch (canvas->shapeKind()) {
    case ShapeKind::Line:
        family = Lines;
        variant = canvas->linePattern() == LinePattern::Dimension ? 3
            : canvas->lineEnding() == LineEnding::DoubleArrow     ? 2
            : canvas->lineEnding() == LineEnding::Arrow           ? 1 : 0;
        break;
    case ShapeKind::Circle: family = Circles; break;
    case ShapeKind::Sector: family = Circles; variant = 2; break;
    case ShapeKind::Ellipse: family = Circles; variant = 3; break;
    case ShapeKind::Triangle: family = Triangles; variant = canvas->triangleVariant(); break;
    case ShapeKind::Rectangle: family = Quads; break;
    case ShapeKind::Polyline:
        family = canvas->quadVariant() > 0 ? Quads : Polygons;
        variant = canvas->quadVariant() > 0 ? canvas->quadVariant() : canvas->polygonSides();
        break;
    case ShapeKind::Axes: family = Extras; break;
    case ShapeKind::Solid3D: family = Solids; variant = canvas->solidKind(); break;
    default: break;
    }
    const auto* it = std::find_if(std::begin(kFigures), std::end(kFigures), [&](const Figure& f) {
        return f.family == family && f.variant == variant;
    });
    return it == std::end(kFigures) ? -1 : int(it - std::begin(kFigures));
}

void EditorShapesPanel::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setFont(editorFont(20.0, QFont::DemiBold));
    p.setPen(m_pal.text);
    p.drawText(QRectF(20.0, 14.0, width() - 80.0, 38.0), Qt::AlignLeft | Qt::AlignVCenter, tr("Figuras"));
}

// ---------------- 8. EditorPaperPanel ----------------

namespace {
constexpr int kPaperTones = 4, kPaperCount = 9; // cuatro colores, el tuyo y cuatro tramas
constexpr int kPaperOther = kPaperTones, kPaperTpl = kPaperTones + 1;
constexpr qreal kPaperPad = 8.0, kPaperGap = 4.0, kPaperCell = 62.0, kPaperToneW = 49.6;

struct PaperColor { const char* hex; const char* name; };
constexpr PaperColor kPaperColors[kPaperTones] = {
    {"#f8f4e8", "Crema"}, {"#ffffff", "Blanco"}, {"#16302a", "Verde pizarra"}, {"#1a1b22", "Negro"}};

struct PaperPattern { BackgroundTemplate tpl; const char* name; };
constexpr PaperPattern kPaperPatterns[kPaperCount - kPaperTpl] = {
    {BackgroundTemplate::Grid, "Cuadrícula"}, {BackgroundTemplate::Dots, "Puntos"},
    {BackgroundTemplate::Ruled, "Rayas"}, {BackgroundTemplate::Blank, "Lisa"}};

QRectF paperCell(int i) {
    if (i < kPaperTpl)
        return {kPaperPad + i * (kPaperToneW + kPaperGap), kPaperPad, kPaperToneW, kPaperToneW};
    return {kPaperPad + (i - kPaperTpl) * (kPaperCell + kPaperGap), kPaperPad + kPaperToneW + kPaperGap, kPaperCell, kPaperCell};
}
}

EditorPaperPanel::EditorPaperPanel(CanvasWidget* canvas, QWidget* parent)
    : EditorGlassCard(parent),
      m_canvas(canvas) {
    setMouseTracking(true);
    const QRectF last = paperCell(kPaperCount - 1);
    setFixedSize(int(last.right() + kPaperPad), int(last.bottom() + kPaperPad));
    hide();
    syncFromCanvas();
}

void EditorPaperPanel::syncFromCanvas() {
    if (!m_canvas)
        return;
    m_currentBg = m_canvas->paperColor();
    m_tpl = m_canvas->backgroundTemplate();
    update();
}

int EditorPaperPanel::cellAt(const QPointF& pos) const {
    for (int i = 0; i < kPaperCount; ++i)
        if (paperCell(i).contains(pos))
            return i;
    return -1;
}

void EditorPaperPanel::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const bool own = std::none_of(std::begin(kPaperColors), std::end(kPaperColors),
                                  [this](const PaperColor& c) { return QColor(QLatin1String(c.hex)).rgb() == m_currentBg.rgb(); });
    for (int i = 0; i < kPaperCount; ++i) {
        const QRectF cell = paperCell(i);
        QColor color = i < kPaperTones ? QColor(QLatin1String(kPaperColors[i].hex)) : QColor();
        if (i == kPaperOther && own)
            color = m_currentBg;
        const bool active = color.isValid() ? color.rgb() == m_currentBg.rgb()
                                            : i >= kPaperTpl && kPaperPatterns[i - kPaperTpl].tpl == m_tpl;
        if (active || i == m_hover) {
            p.setPen(Qt::NoPen);
            p.setBrush(active ? m_pal.fill2 : m_pal.fill1);
            p.drawRoundedRect(cell, 14.0, 14.0);
        }
        if (color.isValid()) {
            const QRectF swatch(cell.center() - QPointF(17.0, 17.0), QSizeF(34.0, 34.0));
            const bool faint = std::abs(qGray(color.rgb()) - qGray(m_pal.panel.rgb())) < 40;
            p.setPen(faint ? QPen(m_pal.text2, 1.25) : QPen(m_dark ? QColor(255, 255, 255, 46) : QColor(0, 0, 0, 46), 0.75));
            p.setBrush(color);
            p.drawRoundedRect(swatch, 10.0, 10.0);
            continue;
        }
        if (i == kPaperOther) {
            paintUiIcon(&p, QRectF(cell.center() - QPointF(10.0, 10.0), QSizeF(20.0, 20.0)), QStringLiteral("plus"), m_pal.text2);
            continue;
        }
        p.save();
        p.translate(cell.center() - QPointF(14.0, 14.0));
        const auto tpl = kPaperPatterns[i - kPaperTpl].tpl;
        p.setPen(QPen(m_pal.text, tpl == BackgroundTemplate::Dots ? 2.6 : 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        if (tpl == BackgroundTemplate::Grid) {
            for (const qreal at : {10.0, 18.0}) {
                p.drawLine(QPointF(4.0, at), QPointF(24.0, at));
                p.drawLine(QPointF(at, 4.0), QPointF(at, 24.0));
            }
        } else if (tpl == BackgroundTemplate::Dots) {
            for (const qreal x : {7.0, 14.0, 21.0})
                for (const qreal y : {7.0, 14.0, 21.0})
                    p.drawPoint(QPointF(x, y));
        } else if (tpl == BackgroundTemplate::Ruled) {
            for (const qreal y : {8.0, 14.0, 20.0})
                p.drawLine(QPointF(4.0, y), QPointF(24.0, y));
        } else {
            p.drawRect(QRectF(6.0, 4.0, 16.0, 20.0));
        }
        p.restore();
    }
}

void EditorPaperPanel::mouseMoveEvent(QMouseEvent* e) {
    const int hover = cellAt(e->position());
    if (hover == m_hover)
        return;
    m_hover = hover;
    setToolTip(hover < 0 ? QString()
                         : QString::fromUtf8(hover < kPaperTones ? kPaperColors[hover].name
                                             : hover == kPaperOther ? "Otro color"
                                                                    : kPaperPatterns[hover - kPaperTpl].name));
    setCursor(hover >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void EditorPaperPanel::leaveEvent(QEvent*) {
    m_hover = -1;
    update();
}

void EditorPaperPanel::mouseReleaseEvent(QMouseEvent* e) {
    const int i = cellAt(e->position());
    if (e->button() != Qt::LeftButton || !m_canvas || i < 0)
        return;
    if (i == kPaperOther) {
        emit otherColorRequested();
        return;
    }
    if (i < kPaperTones)
        m_canvas->setCustomBackground(QColor(QLatin1String(kPaperColors[i].hex)));
    else
        m_canvas->setBackgroundTemplate(kPaperPatterns[i - kPaperTpl].tpl);
    syncFromCanvas();
}

} // namespace finily
