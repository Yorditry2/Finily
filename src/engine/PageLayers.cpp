#include "engine/PageLayers.h"

#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/TextEngine.h"

#include <QPainter>

#include <algorithm>

namespace finily {

QRectF LayerSlice::bounds() const {
    QRectF all;
    for (const auto& i : images)
        all |= i.rect;
    for (const auto& s : shapes)
        all |= s.bounds;
    for (const auto& s : strokes)
        all |= s.bounds;
    for (const auto& t : texts)
        all |= t.bounds;
    return all;
}

void LayerSlice::draw(QPainter& p, bool lightBackground) const {
    for (const auto& i : images)
        if (!i.image.isNull())
            drawImageItem(p, i, i.image);
    for (const bool under : {true, false}) { // sombreados y resaltador, debajo
        for (const auto& s : shapes)
            if ((s.kind == ShapeKind::ShadedRegion) == under)
                drawShape(p, s);
        for (const auto& s : strokes)
            if ((s.tool == ToolType::Highlighter) == under)
                drawStroke(p, s, lightBackground);
    }
    for (const auto& t : texts)
        drawRichTextItem(p, t, !lightBackground);
}

QVector<LayerSlice> pageSlices(const PageData& page, bool hidden) {
    QVector<LayerSlice> slices;
    QVector<bool> shown;
    for (const auto& layer : page.layers) {
        LayerSlice slice;
        slice.id = layer.id;
        slice.opacity = std::clamp(layer.opacity, 0.05, 1.0);
        slices.append(slice);
        shown.append(layer.visible || hidden);
    }
    if (slices.isEmpty()) {
        slices.append(LayerSlice{});
        shown.append(true);
    }
    const auto share = [&](const auto& items, auto member) {
        for (const auto& item : items) {
            if constexpr (requires { item.isPdfPage; })
                if (item.isPdfPage)
                    continue;
            qsizetype at = 0; // lo que no dice su capa, o dice una borrada, es de la primera
            for (qsizetype i = 0; i < slices.size(); ++i)
                if (slices[i].id == item.layerId)
                    at = i;
            (slices[at].*member).append(item);
        }
    };
    share(page.images, &LayerSlice::images);
    share(page.shapes, &LayerSlice::shapes);
    share(page.strokes, &LayerSlice::strokes);
    share(page.texts, &LayerSlice::texts);
    for (qsizetype i = slices.size() - 1; i >= 0; --i)
        if (!shown[i])
            slices.removeAt(i);
    return slices;
}

} // namespace finily
