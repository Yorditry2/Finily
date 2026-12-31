#pragma once

#include "core/Types.h"

#include <QString>

namespace finily::math_ocr_detail {

inline constexpr int kMaxCandidates = 4;
inline constexpr int kDefaultImageSize = 384;
inline constexpr int kLineImageSize = 448;   // lado de la imagen de TexTeller
inline constexpr double kMaxGapRatio = 0.8;  // hueco máximo entre símbolos, en altos de letra

inline bool isRecognizableInkTool(ToolType tool) {
    return tool != ToolType::Highlighter && tool != ToolType::Laser;
}

QString visualDedupKey(const QString& latex);
int userPreferenceScoreForTransition(const QString& fromLatex, const QString& toLatex);

} // namespace finily::math_ocr_detail
