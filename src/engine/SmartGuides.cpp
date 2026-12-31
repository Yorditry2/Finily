#include "engine/SmartGuides.h"

#include <QtGlobal>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace finily {
namespace {

enum class Axis { X, Y };

Axis perpAxis(Axis a) { return a == Axis::X ? Axis::Y : Axis::X; }
double axisMin(const QRectF& r, Axis a) { return a == Axis::X ? r.left() : r.top(); }
double axisMax(const QRectF& r, Axis a) { return a == Axis::X ? r.right() : r.bottom(); }
double axisCenter(const QRectF& r, Axis a) { return a == Axis::X ? r.center().x() : r.center().y(); }
double axisSpan(const QRectF& r, Axis a) { return a == Axis::X ? r.width() : r.height(); }

void setAxisMin(QRectF& r, Axis a, double v) {
    if (a == Axis::X) r.setLeft(v);
    else r.setTop(v);
}

void setAxisMax(QRectF& r, Axis a, double v) {
    if (a == Axis::X) r.setRight(v);
    else r.setBottom(v);
}

QPointF makeAxisPoint(Axis primary, double primaryCoord, double orthoCoord) {
    return primary == Axis::X ? QPointF(primaryCoord, orthoCoord)
                              : QPointF(orthoCoord, primaryCoord);
}

QRectF translateOnAxis(const QRectF& r, Axis a, double delta) {
    return a == Axis::X ? r.translated(delta, 0.0) : r.translated(0.0, delta);
}

bool isValidBox(const QRectF& r) {
    return std::isfinite(r.left()) && std::isfinite(r.top())
        && std::isfinite(r.right()) && std::isfinite(r.bottom())
        && r.width() > 1e-4 && r.height() > 1e-4;
}

QVector<QRectF> sanitizeBoxes(const QVector<QRectF>& raw) {
    QVector<QRectF> out;
    out.reserve(raw.size());
    for (const auto& r : raw) {
        const QRectF nr = r.normalized();
        if (isValidBox(nr))
            out.append(nr);
    }
    return out;
}

double pageMarginForSheet(const QRectF& sheet) {
    return std::clamp(std::min(sheet.width(), sheet.height()) * 0.05, 24.0, 64.0);
}

double sharedMidOrtho(const QRectF& a, const QRectF& b, Axis primary) {
    const Axis ortho = perpAxis(primary);
    return 0.5 * (std::max(axisMin(a, ortho), axisMin(b, ortho))
                  + std::min(axisMax(a, ortho), axisMax(b, ortho)));
}

void resizeBoxOnAxis(QRectF& rect, Axis axis, double targetSize, bool moveMin, bool moveMax) {
    if (moveMax && !moveMin) {
        setAxisMax(rect, axis, axisMin(rect, axis) + targetSize);
    } else if (moveMin && !moveMax) {
        setAxisMin(rect, axis, axisMax(rect, axis) - targetSize);
    } else {
        const double c = axisCenter(rect, axis);
        setAxisMin(rect, axis, c - targetSize * 0.5);
        setAxisMax(rect, axis, c + targetSize * 0.5);
    }
}

struct AxisAlignCandidate {
    bool found = false;
    bool isPageGuide = false;
    bool isCenterGuide = false;
    double delta = 0.0;
    double axisCoord = 0.0;
    double score = std::numeric_limits<double>::infinity();
};

AxisAlignCandidate findAxisAlign(Axis axis,
                                 const QRectF& box,
                                 const QVector<QRectF>& others,
                                 const std::optional<QRectF>& sheetOpt,
                                 double zoom) {
    AxisAlignCandidate best;
    const double objTol = 6.0 / zoom;
    const double edgeTol = 5.5 / zoom;
    const double centerTol = 7.5 / zoom;
    const double centerBonus = 1.5 / zoom;

    if (sheetOpt && isValidBox(*sheetOpt)) {
        const QRectF sheet = sheetOpt->normalized();
        const double sheetC = axisCenter(sheet, axis);
        const double diffC = sheetC - axisCenter(box, axis);
        const double errC = std::abs(diffC);
        if (errC <= centerTol) {
            const double score = errC - centerBonus;
            if (score < best.score)
                best = {true, true, true, diffC, sheetC, score};
        }

        const double margin = pageMarginForSheet(sheet);
        const double sMin = axisMin(sheet, axis);
        const double sMax = axisMax(sheet, axis);
        const std::array<double, 4> pageLines{sMin, sMin + margin, sMax - margin, sMax};
        const std::array<double, 2> boxEdges{axisMin(box, axis), axisMax(box, axis)};
        for (double lineCoord : pageLines) {
            for (double bCoord : boxEdges) {
                const double diff = lineCoord - bCoord;
                const double err = std::abs(diff);
                if (err <= edgeTol && err < best.score)
                    best = {true, true, false, diff, lineCoord, err};
            }
        }
    }

    const std::array<double, 3> boxAnchors{
        axisMin(box, axis), axisCenter(box, axis), axisMax(box, axis)
    };
    for (const QRectF& o : others) {
        const std::array<double, 3> otherAnchors{
            axisMin(o, axis), axisCenter(o, axis), axisMax(o, axis)
        };
        for (double bCoord : boxAnchors) {
            for (double oCoord : otherAnchors) {
                const double diff = oCoord - bCoord;
                const double err = std::abs(diff);
                if (err <= objTol && err < best.score)
                    best = {true, false, false, diff, oCoord, err};
            }
        }
    }
    return best;
}

struct SpacingMatch {
    bool found = false;
    double delta = 0.0;
    double err = std::numeric_limits<double>::infinity();
    QVector<SmartGuide> guides;
};

SpacingMatch findSpacing(Axis axis, const QRectF& box, const QVector<QRectF>& others, double zoom) {
    SpacingMatch best;
    const Axis ortho = perpAxis(axis);
    const double tol = 7.0 / zoom;
    const double minOverlap = -24.0 / zoom;

    QVector<QRectF> band;
    band.reserve(others.size());
    for (const QRectF& o : others) {
        const double overlap = std::min(axisMax(box, ortho), axisMax(o, ortho))
                             - std::max(axisMin(box, ortho), axisMin(o, ortho));
        if (overlap >= minOverlap)
            band.append(o);
    }
    if (band.size() < 2)
        return best;

    std::sort(band.begin(), band.end(), [axis](const QRectF& a, const QRectF& b) {
        const double da = axisMin(a, axis);
        const double db = axisMin(b, axis);
        if (std::abs(da - db) > 1e-4)
            return da < db;
        return axisMax(a, axis) < axisMax(b, axis);
    });

    auto recordTwoGapGuides = [&](double delta, double err, double gap,
                                  const QRectF& firstA, const QRectF& firstB,
                                  const QRectF& secondA, const QRectF& secondB) {
        const QString lbl = QString::number(qRound(gap));
        const double o1 = sharedMidOrtho(firstA, firstB, axis);
        const double o2 = sharedMidOrtho(secondA, secondB, axis);
        best.found = true;
        best.delta = delta;
        best.err = err;
        best.guides = {
            {makeAxisPoint(axis, axisMax(firstA, axis), o1),
             makeAxisPoint(axis, axisMin(firstB, axis), o1),
             lbl, false, SmartGuideKind::Spacing},
            {makeAxisPoint(axis, axisMax(secondA, axis), o2),
             makeAxisPoint(axis, axisMin(secondB, axis), o2),
             lbl, false, SmartGuideKind::Spacing}
        };
    };

    QVector<QPair<double, qsizetype>> centers;
    centers.reserve(band.size());
    for (qsizetype i = 0; i < band.size(); ++i)
        centers.append({axisCenter(band[i], axis), i});
    std::sort(centers.begin(), centers.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    // 1. Centrado equidistante entre 2 vecinos L — [M] — R en O(N log N)
    const double boxCenter = axisCenter(box, axis);
    const double boxSpan = axisSpan(box, axis);
    for (qsizetype i = 0; i < band.size(); ++i) {
        const QRectF& L = band[i];
        const double maxL = axisMax(L, axis);
        const double targetMinR = 2.0 * boxCenter - maxL;
        const double loMinR = std::max(maxL + 2.0, targetMinR - 2.0 * tol);
        const double hiMinR = targetMinR + 2.0 * tol;
        auto it = std::lower_bound(band.cbegin() + i + 1, band.cend(), loMinR,
                                   [axis](const QRectF& r, double value) { return axisMin(r, axis) < value; });
        for (; it != band.cend(); ++it) {
            const qsizetype j = qsizetype(it - band.cbegin());
            const QRectF& R = *it;
            const double minR = axisMin(R, axis);
            if (minR > hiMinR)
                break;
            if (maxL >= minR - 2.0)
                continue;
            const double targetCenter = 0.5 * (maxL + minR);
            const double delta = targetCenter - boxCenter;
            const double err = std::abs(delta);
            const double gap = 0.5 * (minR - maxL - boxSpan);
            if (err > tol || gap < 2.0 || err >= best.err)
                continue;
            bool blocked = false;
            auto cit = std::upper_bound(centers.cbegin(), centers.cend(), maxL,
                                        [](double value, const auto& entry) { return value < entry.first; });
            for (; cit != centers.cend() && cit->first < minR; ++cit) {
                if (cit->second != i && cit->second != j) {
                    blocked = true;
                    break;
                }
            }
            if (blocked)
                continue;
            const QRectF snapped = translateOnAxis(box, axis, delta);
            recordTwoGapGuides(delta, err, gap, L, snapped, snapped, R);
        }
    }

    // 2. Serie hacia adelante A — B — [M] y hacia atrás [M] — A — B
    for (qsizetype i = 0; i + 1 < band.size(); ++i) {
        const QRectF& A = band[i];
        const QRectF& B = band[i + 1];
        const double g = axisMin(B, axis) - axisMax(A, axis);
        if (g < 2.0)
            continue;

        // Adelante: A — B — [M]
        {
            const double delta = (axisMax(B, axis) + g) - axisMin(box, axis);
            const double err = std::abs(delta);
            if (err <= tol && err < best.err) {
                const QRectF snapped = translateOnAxis(box, axis, delta);
                recordTwoGapGuides(delta, err, g, A, B, B, snapped);
            }
        }

        // Atrás: [M] — A — B
        {
            const double delta = (axisMin(A, axis) - g) - axisMax(box, axis);
            const double err = std::abs(delta);
            if (err <= tol && err < best.err) {
                const QRectF snapped = translateOnAxis(box, axis, delta);
                recordTwoGapGuides(delta, err, g, snapped, A, A, B);
            }
        }
    }

    return best;
}

SmartGuide buildPageGuide(Axis axis, double coord, const QRectF& sheet, bool isCenter) {
    const Axis ortho = perpAxis(axis);
    return {
        makeAxisPoint(axis, coord, axisMin(sheet, ortho)),
        makeAxisPoint(axis, coord, axisMax(sheet, ortho)),
        isCenter ? QStringLiteral("Centro") : QString(),
        false,
        SmartGuideKind::PageCenter
    };
}

SmartGuide buildAlignedSpanGuide(Axis axis, double axisCoord, const QRectF& snappedBox,
                                 const QVector<QRectF>& others, double zoom) {
    const Axis ortho = perpAxis(axis);
    const double eps = 0.75 / zoom;
    double minOrtho = axisMin(snappedBox, ortho);
    double maxOrtho = axisMax(snappedBox, ortho);
    for (const QRectF& o : others) {
        if (std::abs(axisMin(o, axis) - axisCoord) <= eps
            || std::abs(axisCenter(o, axis) - axisCoord) <= eps
            || std::abs(axisMax(o, axis) - axisCoord) <= eps) {
            minOrtho = std::min(minOrtho, axisMin(o, ortho));
            maxOrtho = std::max(maxOrtho, axisMax(o, ortho));
        }
    }
    return {
        makeAxisPoint(axis, axisCoord, minOrtho),
        makeAxisPoint(axis, axisCoord, maxOrtho),
        {}, false, SmartGuideKind::Align
    };
}

struct EdgeSnap {
    bool found = false;
    bool isPageGuide = false;
    bool isCenterGuide = false;
    bool snapMinEdge = false;
    double targetCoord = 0.0;
    double score = std::numeric_limits<double>::infinity();
};

EdgeSnap evaluateResizeEdgeSnap(Axis axis,
                                double edgeCoord,
                                bool isMinEdge,
                                const QVector<QRectF>& others,
                                const std::optional<QRectF>& sheetOpt,
                                double zoom) {
    EdgeSnap best;
    const double objTol = 6.0 / zoom;
    const double edgeTol = 5.5 / zoom;
    const double centerTol = 7.5 / zoom;
    const double centerBonus = 1.5 / zoom;

    if (sheetOpt && isValidBox(*sheetOpt)) {
        const QRectF sheet = sheetOpt->normalized();
        const double sheetC = axisCenter(sheet, axis);
        const double errC = std::abs(sheetC - edgeCoord);
        if (errC <= centerTol) {
            const double s = errC - centerBonus;
            if (s < best.score)
                best = {true, true, true, isMinEdge, sheetC, s};
        }
        const double margin = pageMarginForSheet(sheet);
        const double sMin = axisMin(sheet, axis);
        const double sMax = axisMax(sheet, axis);
        for (double lineCoord : {sMin, sMin + margin, sMax - margin, sMax}) {
            const double err = std::abs(lineCoord - edgeCoord);
            if (err <= edgeTol && err < best.score)
                best = {true, true, false, isMinEdge, lineCoord, err};
        }
    }
    for (const QRectF& o : others) {
        for (double oCoord : {axisMin(o, axis), axisCenter(o, axis), axisMax(o, axis)}) {
            const double err = std::abs(oCoord - edgeCoord);
            if (err <= objTol && err < best.score)
                best = {true, false, false, isMinEdge, oCoord, err};
        }
    }
    return best;
}

EdgeSnap pickResizeAxisSnap(Axis axis,
                            const QRectF& rect,
                            bool moveMin,
                            bool moveMax,
                            const QVector<QRectF>& others,
                            const std::optional<QRectF>& sheetOpt,
                            double zoom) {
    EdgeSnap chosen;
    if (moveMin) {
        EdgeSnap s = evaluateResizeEdgeSnap(axis, axisMin(rect, axis), true, others, sheetOpt, zoom);
        if (s.found && s.targetCoord < axisMax(rect, axis) - 2.0)
            chosen = s;
    }
    if (moveMax) {
        EdgeSnap s = evaluateResizeEdgeSnap(axis, axisMax(rect, axis), false, others, sheetOpt, zoom);
        if (s.found && s.targetCoord > axisMin(rect, axis) + 2.0
            && (!chosen.found || s.score < chosen.score)) {
            chosen = s;
        }
    }
    return chosen;
}

std::optional<QRectF> findEqualSpanBox(Axis axis,
                                       const QRectF& rect,
                                       const QVector<QRectF>& others,
                                       double zoom) {
    const double objTol = 6.0 / zoom;
    double bestErr = objTol + 1e-9;
    double bestDist = std::numeric_limits<double>::infinity();
    std::optional<QRectF> match;
    const double curSpan = axisSpan(rect, axis);
    for (const QRectF& o : others) {
        const double oSpan = axisSpan(o, axis);
        const double err = std::abs(curSpan - oSpan);
        if (err <= objTol && oSpan > 2.0) {
            const QPointF d = o.center() - rect.center();
            const double dist = std::hypot(d.x(), d.y());
            if (err + 1e-4 < bestErr || (std::abs(err - bestErr) <= 1e-4 && dist < bestDist)) {
                bestErr = err;
                bestDist = dist;
                match = o;
            }
        }
    }
    return match;
}

SmartGuide makeEqualSpanGuide(Axis axis, const QRectF& box) {
    const double orthoMid = axisCenter(box, perpAxis(axis));
    return {
        makeAxisPoint(axis, axisMin(box, axis), orthoMid),
        makeAxisPoint(axis, axisMax(box, axis), orthoMid),
        QStringLiteral("="),
        false,
        SmartGuideKind::EqualSize
    };
}

} // namespace

BoxSnapResult snapMovingBoxWithGuides(const QRectF& proposedBox, const BoxSnapContext& ctx) {
    BoxSnapResult result;
    const QRectF box = proposedBox.normalized();
    if (ctx.bypassSnap || !ctx.options.enabled || !ctx.options.alignXY || !isValidBox(box))
        return result;

    const double zoom = std::max(0.01, ctx.zoom);
    const QVector<QRectF> others = sanitizeBoxes(ctx.otherBoxes);

    const AxisAlignCandidate alignX = findAxisAlign(Axis::X, box, others, ctx.sheetRect, zoom);
    if (alignX.found) {
        result.delta.setX(alignX.delta);
        result.snappedX = true;
    }

    const AxisAlignCandidate alignY = findAxisAlign(Axis::Y, box, others, ctx.sheetRect, zoom);
    if (alignY.found) {
        result.delta.setY(alignY.delta);
        result.snappedY = true;
    }

    SpacingMatch spacingX;
    if (!result.snappedX) {
        spacingX = findSpacing(Axis::X, box.translated(0.0, result.delta.y()), others, zoom);
        if (spacingX.found) {
            result.delta.setX(spacingX.delta);
            result.snappedX = true;
        }
    }

    SpacingMatch spacingY;
    if (!result.snappedY) {
        spacingY = findSpacing(Axis::Y, box.translated(result.delta.x(), 0.0), others, zoom);
        if (spacingY.found) {
            result.delta.setY(spacingY.delta);
            result.snappedY = true;
        }
    }

    const QRectF snappedBox = box.translated(result.delta);
    auto emitAxisGuides = [&](Axis axis, const AxisAlignCandidate& align, const SpacingMatch& spacing) {
        if (align.found) {
            if (align.isPageGuide && ctx.sheetRect)
                result.guides.append(buildPageGuide(axis, align.axisCoord, ctx.sheetRect->normalized(), align.isCenterGuide));
            else
                result.guides.append(buildAlignedSpanGuide(axis, align.axisCoord, snappedBox, others, zoom));
        } else if (spacing.found) {
            result.guides += spacing.guides;
        }
    };

    emitAxisGuides(Axis::X, alignX, spacingX);
    emitAxisGuides(Axis::Y, alignY, spacingY);
    return result;
}

ResizeSnapResult snapResizedBoxWithGuides(const QRectF& proposedRect,
                                          bool moveLeft, bool moveRight,
                                          bool moveTop, bool moveBottom,
                                          const BoxSnapContext& ctx,
                                          bool allowSquareRatio) {
    ResizeSnapResult result{proposedRect, {}, false, false};
    QRectF rect = proposedRect.normalized();
    if (ctx.bypassSnap || !ctx.options.enabled || !ctx.options.alignXY || !isValidBox(rect))
        return result;

    const double zoom = std::max(0.01, ctx.zoom);
    const QVector<QRectF> others = sanitizeBoxes(ctx.otherBoxes);

    const EdgeSnap snapX = pickResizeAxisSnap(Axis::X, rect, moveLeft, moveRight, others, ctx.sheetRect, zoom);
    if (snapX.found) {
        if (snapX.snapMinEdge) setAxisMin(rect, Axis::X, snapX.targetCoord);
        else setAxisMax(rect, Axis::X, snapX.targetCoord);
        result.snappedX = true;
    }

    const EdgeSnap snapY = pickResizeAxisSnap(Axis::Y, rect, moveTop, moveBottom, others, ctx.sheetRect, zoom);
    if (snapY.found) {
        if (snapY.snapMinEdge) setAxisMin(rect, Axis::Y, snapY.targetCoord);
        else setAxisMax(rect, Axis::Y, snapY.targetCoord);
        result.snappedY = true;
    }

    std::optional<QRectF> eqWidthRef;
    if (!result.snappedX && (moveLeft || moveRight)) {
        eqWidthRef = findEqualSpanBox(Axis::X, rect, others, zoom);
        if (eqWidthRef) {
            resizeBoxOnAxis(rect, Axis::X, eqWidthRef->width(), moveLeft, moveRight);
            result.snappedX = true;
        }
    }

    std::optional<QRectF> eqHeightRef;
    if (!result.snappedY && (moveTop || moveBottom)) {
        eqHeightRef = findEqualSpanBox(Axis::Y, rect, others, zoom);
        if (eqHeightRef) {
            resizeBoxOnAxis(rect, Axis::Y, eqHeightRef->height(), moveTop, moveBottom);
            result.snappedY = true;
        }
    }

    bool squareApplied = false;
    if (allowSquareRatio && (moveLeft || moveRight) && (moveTop || moveBottom)
        && !(result.snappedX && result.snappedY)) {
        const double w = rect.width();
        const double h = rect.height();
        if (std::abs(w - h) <= 6.5 / zoom && std::max(w, h) > 2.0) {
            const double side = result.snappedX ? w : (result.snappedY ? h : 0.5 * (w + h));
            resizeBoxOnAxis(rect, Axis::X, side, moveLeft, moveRight);
            resizeBoxOnAxis(rect, Axis::Y, side, moveTop, moveBottom);
            result.snappedX = true;
            result.snappedY = true;
            squareApplied = true;
        }
    }

    auto emitResizeGuides = [&](Axis axis, const EdgeSnap& snap, const std::optional<QRectF>& eqRef) {
        if (snap.found) {
            if (snap.isPageGuide && ctx.sheetRect)
                result.guides.append(buildPageGuide(axis, snap.targetCoord, ctx.sheetRect->normalized(), snap.isCenterGuide));
            else
                result.guides.append(buildAlignedSpanGuide(axis, snap.targetCoord, rect, others, zoom));
        } else if (eqRef && !squareApplied) {
            result.guides.append(makeEqualSpanGuide(axis, *eqRef));
            result.guides.append(makeEqualSpanGuide(axis, rect));
        }
    };

    emitResizeGuides(Axis::X, snapX, eqWidthRef);
    emitResizeGuides(Axis::Y, snapY, eqHeightRef);

    if (squareApplied) {
        const bool antiDiag = (moveLeft != moveRight) && (moveTop != moveBottom) && (moveLeft != moveTop);
        const QPointF diagA = antiDiag ? rect.topRight() : rect.topLeft();
        const QPointF diagB = antiDiag ? rect.bottomLeft() : rect.bottomRight();
        result.guides.append({diagA, diagB, QStringLiteral("1:1"), false, SmartGuideKind::EqualSize});
    }

    result.rect = rect;
    return result;
}

} // namespace finily
