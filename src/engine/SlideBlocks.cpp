#include "engine/SlideBlocks.h"

#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/TextEngine.h"

#include <QColor>
#include <QRegularExpression>
#include <QString>

#include <algorithm>

namespace finily {
namespace {

const QVector<SlideBlockInfo>& catalog() {
    static const QVector<SlideBlockInfo> kBlocks{
        {SlideBlockKind::ProblemWithChoices, "problem-with-choices", "Problema + claves A–E",
         "Etiqueta, enunciado con ancho fijo y cinco alternativas"},
        {SlideBlockKind::TheoremCard, "theorem-card", "Teorema / Propiedad",
         "Tarjeta con borde de acento, título y cuerpo"},
        {SlideBlockKind::TitleRibbonCombo, "title-ribbon-combo", "Cinta + título + bajada",
         "Combinación tipográfica lista para una diapo"},
    };
    return kBlocks;
}

QColor blockInk(const ThemeConfig& theme) {
    return theme.uiText.isValid() ? theme.uiText
                                  : QColor(theme.isDark ? "#f8fafc" : "#0f172a");
}

QColor blockMuted(const ThemeConfig& theme) {
    return theme.uiMuted.isValid() ? theme.uiMuted
                                   : QColor(theme.isDark ? "#94a3b8" : "#64748b");
}

QColor blockAccent(const ThemeConfig& theme) {
    return theme.accent.isValid() ? theme.accent
                                  : QColor(theme.isDark ? "#34d399" : "#2563eb");
}

struct BlockBuilder {
    const ThemeConfig& theme;
    QString group = freshId();
    GeneratedSlideBlock result{};

    void text(const QString& value, const QPointF& pos, double size, int fontIndex,
              const QColor& color, bool bold = false,
              TextEffect effect = TextEffect::None, const QColor& effectColor = QColor(),
              double wrapWidth = 0.0, double lineHeight = 1.22) {
        TextItem item;
        item.id = freshId();
        item.groupId = group;
        item.baseLayer = true;
        item.pos = pos;
        item.text = value;
        item.color = color;
        item.fontSize = size;
        item.fontFamilyIndex = fontIndex;
        item.bold = bold;
        item.effect = effect;
        if (effectColor.isValid())
            item.effectColor = effectColor;
        item.wrapWidth = wrapWidth;
        item.lineHeight = lineHeight;
        item.bounds = computeTextWorldBounds(item);
        result.texts.append(item);
    }

    void line(const QPointF& a, const QPointF& b, const QColor& color, double size,
              LinePattern pattern = LinePattern::Solid) {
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
        result.shapes.append(shape);
    }
};

} // namespace

const QVector<SlideBlockInfo>& slideBlockCatalog() {
    return catalog();
}

GeneratedSlideBlock buildSlideBlock(SlideBlockKind kind, const QPointF& centerWorld,
                                    const ThemeConfig& theme, int problemOrdinal) {
    BlockBuilder b{theme};
    const QColor ink = blockInk(theme);
    const QColor muted = blockMuted(theme);
    const QColor accent = blockAccent(theme);
    const double cx = centerWorld.x();
    const double cy = centerWorld.y();
    const QColor soft = theme.isDark ? QColor(255, 255, 255, 20) : QColor(15, 23, 42, 16);
    const int ordinal = std::max(1, problemOrdinal);

    switch (kind) {
    case SlideBlockKind::ProblemWithChoices: {
        const QString ordinalText = QString::number(ordinal).rightJustified(2, QLatin1Char('0'));
        b.line({cx - 274.0, cy - 168.0}, {cx - 274.0, cy + 168.0}, accent, 5.0);
        b.line({cx - 266.0, cy + 186.0}, {cx + 258.0, cy + 186.0}, soft, 2.0);
        b.text(QStringLiteral("PROBLEMA ") + ordinalText, {cx - 252.0, cy - 166.0},
               40.0, 4, ink, true, TextEffect::Pill, accent);
        b.text(QStringLiteral("Enunciado del problema. Doble clic para editarlo."),
               {cx - 252.0, cy - 92.0}, 30.0, 0, ink, false, TextEffect::None, QColor(),
               480.0, 1.32);
        b.text(QStringLiteral("A)  Primera opción\nB)  Segunda opción\nC)  Tercera opción\n"
                              "D)  Cuarta opción\nE)  Quinta opción"),
               {cx - 252.0, cy + 16.0}, 27.0, 2, muted, false, TextEffect::None, QColor(),
               480.0, 1.5);
        break;
    }
    case SlideBlockKind::TheoremCard: {
        const QRectF card(cx - 260.0, cy - 140.0, 520.0, 280.0);
        b.line(card.topLeft(), card.topRight(), soft, 2.0);
        b.line(card.bottomLeft(), card.bottomRight(), soft, 2.0);
        b.line(card.topRight(), card.bottomRight(), soft, 2.0);
        b.line({card.left(), card.top()}, {card.left(), card.bottom()}, accent, 6.0);
        b.text(QStringLiteral("TEOREMA / PROPIEDAD"), {cx - 230.0, cy - 112.0},
               28.0, 5, accent, true);
        b.text(QStringLiteral("Escribe aquí el enunciado.\nDoble clic para editar este texto."),
               {cx - 230.0, cy - 50.0}, 28.0, 7, ink, false, TextEffect::None, QColor(),
               450.0, 1.38);
        break;
    }
    case SlideBlockKind::TitleRibbonCombo: {
        b.text(QStringLiteral("CURSO   ·   UNIDAD 01"), {cx - 300.0, cy - 170.0},
               26.0, 5, ink, true, TextEffect::Pill, accent);
        b.text(QStringLiteral("TÍTULO DE LA DIAPO"), {cx - 300.0, cy - 110.0},
               64.0, 3, ink, true,
               theme.isDark ? TextEffect::Retro3D : TextEffect::None,
               QColor(theme.isDark ? "#059669" : "#f59e0b"), 620.0, 1.1);
        b.line({cx - 300.0, cy + 8.0}, {cx + 300.0, cy + 8.0}, soft, 2.0);
        b.text(QStringLiteral("Una bajada breve que sitúa el tema de la clase"),
               {cx - 300.0, cy + 44.0}, 28.0, 6, muted, false, TextEffect::None,
               QColor(), 620.0);
        break;
    }
    }
    return b.result;
}

int nextProblemOrdinal(const QVector<PageData>& pages) {
    static const QRegularExpression pattern(QStringLiteral("PROBLEMA\\s*0*(\\d+)"),
                                            QRegularExpression::CaseInsensitiveOption);
    int highest = 0;
    for (const auto& page : pages) {
        for (const auto& item : page.texts) {
            auto match = pattern.match(item.text);
            while (match.hasMatch()) {
                bool ok = false;
                const int number = match.captured(1).toInt(&ok);
                if (ok)
                    highest = std::max(highest, number);
                match = pattern.match(item.text, match.capturedEnd());
            }
        }
    }
    return highest + 1;
}

} // namespace finily
