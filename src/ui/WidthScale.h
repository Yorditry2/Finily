#pragma once

#include "core/Types.h"

#include <algorithm>
#include <array>
#include <cmath>

// Los grosores van del 1 al 10. Los tres puntos de la barra son tres atajos a esa misma escala:
// el 7 de uno es igual al 7 de otro. Cada paso crece en la misma proporción.
namespace finily::widthscale {

inline constexpr int kSteps = 10;

enum class Family { Pen, Highlighter, Eraser, Laser }; // Pen: los tres lápices y las figuras

constexpr Family familyOf(ToolType tool) {
    switch (tool) {
    case ToolType::Highlighter: return Family::Highlighter;
    case ToolType::Eraser: return Family::Eraser;
    case ToolType::Laser: return Family::Laser;
    default: return Family::Pen;
    }
}

constexpr std::array<double, 2> limits(Family family) { // el 1 y el 10
    switch (family) {
    case Family::Highlighter: return {3.0, 60.0};
    case Family::Eraser: return {5.0, 100.0};
    case Family::Laser: return {2.0, 40.0};
    case Family::Pen: break;
    }
    return {0.3, 24.0};
}

inline double widthAt(Family family, int step) {
    const auto [lo, hi] = limits(family);
    const double t = double(std::clamp(step, 1, kSteps) - 1) / (kSteps - 1);
    return std::round(lo * std::pow(hi / lo, t) * 100.0) / 100.0;
}

// El paso más cercano: los grosores de antes no caen justo en uno.
inline int stepOf(Family family, double width) {
    const auto [lo, hi] = limits(family);
    const double t = std::log(std::clamp(width, lo, hi) / lo) / std::log(hi / lo);
    return 1 + int(std::lround(t * (kSteps - 1)));
}

// Los pasos de fábrica. La Caligrafía va más gruesa: en fino no se nota su forma.
constexpr std::array<int, 3> factorySteps(Family family, int tip = int(PenTip::Fountain)) {
    if (family == Family::Pen && tip == int(PenTip::Calligraphy))
        return {4, 6, 8};
    return {3, 5, 7};
}

inline std::array<double, 3> widthsAt(Family family, const std::array<int, 3>& steps) {
    return {widthAt(family, steps[0]), widthAt(family, steps[1]), widthAt(family, steps[2])};
}

inline std::array<double, 3> factoryWidths(Family family, int tip = int(PenTip::Fountain)) {
    return widthsAt(family, factorySteps(family, tip));
}

} // namespace finily::widthscale
