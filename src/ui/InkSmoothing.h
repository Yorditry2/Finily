#pragma once

#include "engine/LiveStroke.h"
#include <array>

namespace finily {

// La muestra en Ajustes usa la misma escala de suavizado que el lienzo.
inline void configureInkSmoothing(InkSmoother& smoother, double strength, bool hardware, double zoom) {
    constexpr std::array<double, 3> kSteadinessSigmaWorld = {0.95, 1.85, 2.90};
    constexpr std::array<double, 3> kMouseSteadinessSigmaPx = {2.4, 4.8, 8.0};
    constexpr double kMouseMinStepPx = 2.2;
    const int presetIdx = stabilizerPresetIndex(strength);
    const double sigmaScreen = hardware
        ? kSteadinessSigmaWorld[size_t(presetIdx)]
        : kMouseSteadinessSigmaPx[size_t(presetIdx)];
    const double minStepPx = hardware ? InkSmoother::kMinStepPx : kMouseMinStepPx;
    const int radius = hardware
        ? std::min(InkSmoother::kMaxRadius, 3 + qRound(3.0 * strength))
        : std::min(InkSmoother::kMaxRadius, 4 + qRound(4.0 * strength));
    smoother.reset(sigmaScreen / zoom, radius, minStepPx / zoom);
}

} // namespace finily
