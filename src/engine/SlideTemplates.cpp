#include "engine/SlideTemplates.h"

#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/TextEngine.h"

#include <QLinearGradient>
#include <QPainter>

#include <cmath>

namespace finily {
namespace {

const QVector<SlideLayoutInfo>& catalog() {
    static const QVector<SlideLayoutInfo> kLayouts{
        {SlideLayoutKind::TitleCover, "title-cover", "Portada de clase",
         "Etiqueta, titular de impacto y pie del docente"},
        {SlideLayoutKind::ProblemHalfBoard, "problem-half-board", "Problema + pizarra",
         "Enunciado y claves a la izquierda; desarrollo a mano a la derecha"},
        {SlideLayoutKind::TopProblemFullBoard, "top-problem-full-board", "Enunciado arriba",
         "Franja compacta con claves y el 75 % inferior libre"},
        {SlideLayoutKind::TheoryTwoColumns, "theory-two-columns", "Teoría + ejemplo",
         "Definición a la izquierda y aplicación en vivo a la derecha"},
        {SlideLayoutKind::ConceptFocus, "concept-focus", "Concepto central",
         "Titular grande y tres tarjetas resumen"},
        {SlideLayoutKind::BlankBoard, "blank-board", "Pizarra limpia",
         "Solo cintillo discreto; 92 % libre para dictar"},
    };
    return kLayouts;
}

QColor inkColor(const ThemeConfig& theme) {
    return theme.uiText.isValid() ? theme.uiText
                                  : QColor(theme.isDark ? "#f8fafc" : "#0f172a");
}

QColor mutedColor(const ThemeConfig& theme) {
    return theme.uiMuted.isValid() ? theme.uiMuted
                                   : QColor(theme.isDark ? "#94a3b8" : "#64748b");
}

QColor accentColor(const ThemeConfig& theme) {
    return theme.accent.isValid() ? theme.accent
                                  : QColor(theme.isDark ? "#34d399" : "#2563eb");
}

QColor softColor(const ThemeConfig& theme) {
    return theme.isDark ? QColor(255, 255, 255, 14) : QColor(15, 23, 42, 10);
}

struct SlideBuilder {
    const ThemeConfig& theme;
    QString group = freshId();
    QVector<ShapeItem> shapes{};
    QVector<TextItem> texts{};

    TextItem& text(const QString& value, double x, double y, double size, int fontIndex,
                   const QColor& color, bool bold = false,
                   TextAlign align = TextAlign::Left,
                   TextEffect effect = TextEffect::None,
                   const QColor& effectColor = QColor(),
                   double wrapWidth = 0.0,
                   double lineHeight = 1.22) {
        TextItem item;
        item.id = freshId();
        item.groupId = group;
        item.baseLayer = true;
        item.pos = {x, y};
        item.text = value;
        item.color = color;
        item.fontSize = size;
        item.fontFamilyIndex = fontIndex;
        item.bold = bold;
        item.align = align;
        item.effect = effect;
        if (effectColor.isValid())
            item.effectColor = effectColor;
        item.wrapWidth = wrapWidth;
        item.lineHeight = lineHeight;
        item.bounds = computeTextWorldBounds(item);
        texts.append(item);
        return texts.last();
    }

    ShapeItem& line(const QPointF& a, const QPointF& b, const QColor& color,
                    double size = 2.0, LinePattern pattern = LinePattern::Solid) {
        ShapeItem shape;
        shape.id = freshId();
        shape.groupId = group;
        shape.baseLayer = true;
        shape.kind = ShapeKind::Line;
        shape.color = color;
        shape.size = size;
        shape.linePattern = pattern;
        shape.vertices = {a, b};
        shape.bounds = computeShapeBounds(shape);
        shapes.append(shape);
        return shapes.last();
    }
};

void addPageNumber(SlideBuilder& b, int slideNumber) {
    b.text(QString::number(std::max(1, slideNumber)).rightJustified(2, QLatin1Char('0')),
           540.0, 300.0, 22.0, 2, mutedColor(b.theme), false, TextAlign::Right);
}

} // namespace

const QVector<SlideLayoutInfo>& slideLayoutCatalog() {
    return catalog();
}

void drawPageBackdrop(QPainter& painter, const QRectF& rect, const PageBackdrop& backdrop) {
    if (!backdrop.isValid() || rect.isEmpty())
        return;
    const QColor start = backdrop.solidColor;
    const QColor end = backdrop.gradientEndColor.isValid() ? backdrop.gradientEndColor : start;
    if (end == start) {
        painter.fillRect(rect, start);
        return;
    }
    const double angle = std::isfinite(backdrop.gradientAngleDeg)
                       ? backdrop.gradientAngleDeg : 135.0;
    const double radians = qDegreesToRadians(angle);
    const QPointF center = rect.center();
    const double half = 0.5 * std::hypot(rect.width(), rect.height());
    const QPointF direction(std::cos(radians), std::sin(radians));
    QLinearGradient gradient(center - direction * half, center + direction * half);
    gradient.setColorAt(0.0, start);
    gradient.setColorAt(1.0, end);
    painter.fillRect(rect, gradient);
}

PageData buildSlidePage(SlideLayoutKind kind, const ThemeConfig& theme, int slideNumber,
                        const QString& courseTag, const QString& titleText,
                        const std::optional<PageBackdrop>& backdrop) {
    SlideBuilder b{theme};
    const QColor ink = inkColor(theme);
    const QColor muted = mutedColor(theme);
    const QColor accent = accentColor(theme);
    const QString tag = courseTag.trimmed().isEmpty() ? QStringLiteral("CLASE") : courseTag.trimmed();
    const QString title = titleText.trimmed().isEmpty()
                        ? QStringLiteral("TÍTULO DE LA CLASE") : titleText.trimmed();

    switch (kind) {
    case SlideLayoutKind::TitleCover: {
        b.text(tag + QStringLiteral("   ·   SEMANA 01"), -520.0, -262.0, 26.0, 5,
               ink, true, TextAlign::Left, TextEffect::Pill, accent);
        b.text(title, -520.0, -168.0, 82.0, 3, ink, true, TextAlign::Left,
               theme.isDark ? TextEffect::Retro3D : TextEffect::None,
               QColor(theme.isDark ? "#059669" : "#f59e0b"), 1040.0, 1.12);
        b.text(QStringLiteral("Conceptos, ejemplo y práctica en una sola clase"),
               -518.0, 12.0, 30.0, 6, muted, false, TextAlign::Left,
               TextEffect::None, QColor(), 1000.0);
        b.line({-520.0, 78.0}, {520.0, 78.0}, softColor(theme), 2.0);
        b.text(QStringLiteral("Apuntes de clase  ·  Finily"), -518.0, 258.0, 22.0, 0, muted);
        addPageNumber(b, slideNumber);
        break;
    }
    case SlideLayoutKind::ProblemHalfBoard: {
        b.text(QStringLiteral("PROBLEMA ") + QString::number(slideNumber).rightJustified(2, QLatin1Char('0')),
               -560.0, -305.0, 40.0, 4, ink, true, TextAlign::Left,
               TextEffect::Pill, accent);
        b.text(QStringLiteral("Enunciado del problema. Doble clic para editarlo."),
               -560.0, -220.0, 30.0, 0, ink, false, TextAlign::Left,
               TextEffect::None, QColor(), 470.0, 1.32);
        b.text(QStringLiteral("A)  Primera opción\nB)  Segunda opción\nC)  Tercera opción\n"
                              "D)  Cuarta opción\nE)  Quinta opción"),
               -560.0, -78.0, 28.0, 2, muted, false, TextAlign::Left,
               TextEffect::None, QColor(), 470.0, 1.55);
        b.line({40.0, -310.0}, {40.0, 300.0}, softColor(theme), 3.0);
        b.text(QStringLiteral("ZONA DE DESARROLLO"), 90.0, -270.0, 22.0, 5, muted, true);
        for (int i = 0; i < 3; ++i)
            b.line({90.0, -180.0 + i * 120.0}, {570.0, -180.0 + i * 120.0},
                   softColor(theme), 1.4, LinePattern::Dotted);
        addPageNumber(b, slideNumber);
        break;
    }
    case SlideLayoutKind::TopProblemFullBoard: {
        b.text(tag + QStringLiteral("   ·   PROBLEMA ") +
                   QString::number(slideNumber).rightJustified(2, QLatin1Char('0')),
               -560.0, -318.0, 30.0, 4, ink, true, TextAlign::Left,
               TextEffect::Pill, accent);
        b.text(titleText.trimmed().isEmpty() ? QStringLiteral("Enunciado en dos líneas, listo para editar.")
                                             : titleText.trimmed(),
               -560.0, -262.0, 30.0, 0, ink, false, TextAlign::Left,
               TextEffect::None, QColor(), 1120.0, 1.25);
        b.text(QStringLiteral("A)  Opción A     B)  Opción B     C)  Opción C     D)  Opción D     E)  Opción E"),
               -560.0, -190.0, 25.0, 2, muted, false, TextAlign::Left,
               TextEffect::None, QColor(), 1120.0);
        b.line({-560.0, -140.0}, {560.0, -140.0}, softColor(theme), 3.0);
        b.text(QStringLiteral("DESARROLLO EN CLASE"), -556.0, 292.0, 20.0, 5, muted, true);
        addPageNumber(b, slideNumber);
        break;
    }
    case SlideLayoutKind::TheoryTwoColumns: {
        b.text(tag + QStringLiteral("   ·   TEORÍA"), -560.0, -302.0, 24.0, 5,
               ink, true, TextAlign::Left, TextEffect::Pill, accent);
        b.text(titleText.trimmed().isEmpty() ? QStringLiteral("Definición y propiedad")
                                             : titleText.trimmed(),
               -560.0, -238.0, 54.0, 3, ink, true, TextAlign::Left,
               TextEffect::None, QColor(), 1120.0);
        b.line({-560.0, -150.0}, {560.0, -150.0}, softColor(theme), 3.0);
        b.line({0.0, -120.0}, {0.0, 290.0}, softColor(theme), 2.0, LinePattern::Dotted);
        b.text(QStringLiteral("01   DEFINICIÓN"), -540.0, -104.0, 28.0, 5, accent, true);
        b.text(QStringLiteral("Escribe aquí la definición principal.\nDoble clic para editar este texto."),
               -540.0, -44.0, 27.0, 7, ink, false, TextAlign::Left,
               TextEffect::None, QColor(), 490.0, 1.36);
        b.text(QStringLiteral("02   EJEMPLO EN VIVO"), 40.0, -104.0, 28.0, 5, accent, true);
        b.text(QStringLiteral("Resuelve un caso en la pizarra con la Wacom.\nLa capa base permanece intacta."),
               40.0, -44.0, 27.0, 7, ink, false, TextAlign::Left,
               TextEffect::None, QColor(), 490.0, 1.36);
        addPageNumber(b, slideNumber);
        break;
    }
    case SlideLayoutKind::ConceptFocus: {
        b.text(QStringLiteral("CONCEPTO CLAVE"), 0.0, -296.0, 26.0, 5, ink, true,
               TextAlign::Center, TextEffect::Pill, accent);
        b.text(titleText.trimmed().isEmpty() ? QStringLiteral("IDEA CENTRAL") : titleText.trimmed(),
               0.0, -220.0, 74.0, 3, ink, true, TextAlign::Center,
               theme.isDark ? TextEffect::Retro3D : TextEffect::None,
               QColor(theme.isDark ? "#059669" : "#f59e0b"), 1120.0, 1.1);
        const double centers[3] = {-420.0, 0.0, 420.0};
        const char* headings[3] = {"01  CONTEXTO", "02  REGLA", "03  EJEMPLO"};
        const char* bodies[3] = {"¿Por qué aparece\neste concepto?",
                                 "La regla que hay\nque recordar",
                                 "Un caso sencillo\npara aplicarla"};
        for (int i = 0; i < 3; ++i) {
            b.text(QString::fromLatin1(headings[i]), centers[i], 10.0, 26.0, 5,
                   accent, true, TextAlign::Center);
            b.line({centers[i] - 130.0, 52.0}, {centers[i] + 130.0, 52.0},
                   softColor(theme), 2.0);
            b.text(QString::fromLatin1(bodies[i]), centers[i], 74.0, 26.0, 7,
                   ink, false, TextAlign::Center, TextEffect::None, QColor(), 330.0, 1.4);
        }
        addPageNumber(b, slideNumber);
        break;
    }
    case SlideLayoutKind::BlankBoard: {
        b.text(tag, -560.0, -322.0, 22.0, 5, ink, true, TextAlign::Left,
               TextEffect::Pill, accent);
        b.text(titleText.trimmed().isEmpty() ? QStringLiteral("Tema de la clase") : titleText.trimmed(),
               -560.0, -278.0, 32.0, 0, muted);
        b.line({-560.0, -226.0}, {560.0, -226.0}, softColor(theme), 2.0);
        addPageNumber(b, slideNumber);
        break;
    }
    }

    PageData page;
    page.shapes = std::move(b.shapes);
    page.texts = std::move(b.texts);
    page.backdrop = backdrop;
    return page;
}

} // namespace finily
