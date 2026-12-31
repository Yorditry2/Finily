#pragma once

#include "core/Types.h"

#include <QRectF>
#include <QVector>

#include <algorithm>

namespace finily::text_ocr_detail {

inline bool isInkStroke(const Stroke& s) {
    return !s.points.isEmpty() && s.tool != ToolType::Highlighter && s.tool != ToolType::Laser;
}

inline double medianValue(QVector<double> values) {
    if (values.isEmpty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const qsizetype mid = values.size() / 2;
    return (values.size() % 2) ? values[mid] : (values[mid - 1] + values[mid]) * 0.5;
}

struct StrokeItem {
    const Stroke* stroke = nullptr;
    QRectF bounds;
};

} // namespace finily::text_ocr_detail
