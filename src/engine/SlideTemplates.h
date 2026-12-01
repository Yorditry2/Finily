#pragma once

#include "core/Types.h"

#include <QString>
#include <QVector>
#include <optional>

class QPainter;

namespace finily {

enum class SlideLayoutKind : int {
    TitleCover = 0,
    ProblemHalfBoard = 1,
    TopProblemFullBoard = 2,
    TheoryTwoColumns = 3,
    ConceptFocus = 4,
    BlankBoard = 5
};

struct SlideLayoutInfo {
    SlideLayoutKind kind;
    const char* id;
    const char* title;
    const char* subtitle;
};

const QVector<SlideLayoutInfo>& slideLayoutCatalog();

// Página 16:9 (-640,-360 .. 640,360). Todos los elementos generados llevan
// baseLayer = true y comparten un groupId por diapositiva.
PageData buildSlidePage(SlideLayoutKind kind, const ThemeConfig& theme,
                        int slideNumber = 1,
                        const QString& courseTag = QStringLiteral("CLASE"),
                        const QString& titleText = {},
                        const std::optional<PageBackdrop>& backdrop = std::nullopt);

// Degradado lineal de 2 paradas (o color sólido) 100 % vectorial.
void drawPageBackdrop(QPainter& painter, const QRectF& rect, const PageBackdrop& backdrop);

} // namespace finily
