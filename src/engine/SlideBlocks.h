#pragma once

#include "core/Types.h"

#include <QPointF>
#include <QVector>

namespace finily {

enum class SlideBlockKind : int {
    ProblemWithChoices = 0,
    TheoremCard = 1,
    TitleRibbonCombo = 2
};

struct SlideBlockInfo {
    SlideBlockKind kind;
    const char* id;
    const char* title;
    const char* subtitle;
};

const QVector<SlideBlockInfo>& slideBlockCatalog();

struct GeneratedSlideBlock {
    QVector<ShapeItem> shapes;
    QVector<TextItem> texts;
};

// Bloque agrupado (groupId común) centrado en centerWorld. Cada texto sigue
// siendo editable con doble clic; los elementos marcan baseLayer = true.
GeneratedSlideBlock buildSlideBlock(SlideBlockKind kind, const QPointF& centerWorld,
                                    const ThemeConfig& theme, int problemOrdinal = 1);

// Autodetecta el siguiente ordinal de "PROBLEMA 01", "PROBLEMA 02", ...
int nextProblemOrdinal(const QVector<PageData>& pages);

} // namespace finily
