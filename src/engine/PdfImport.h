#pragma once

#include "core/Types.h"

namespace finily {

QVector<ImageItem> importPdfPages(const QString& filePath, double startY = 40.0);

} // namespace finily
