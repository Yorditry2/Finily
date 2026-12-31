#pragma once

#include <QString>

namespace finily::math_ocr_detail {

inline constexpr int kMaxCandidates = 4;

QString visualDedupKey(const QString& latex);
int userPreferenceScoreForTransition(const QString& fromLatex, const QString& toLatex);

} // namespace finily::math_ocr_detail
