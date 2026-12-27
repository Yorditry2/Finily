#include "engine/HandwritingRefiner.h"

#include "engine/InkEngine.h"

#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace finily {
namespace {

struct SelectedStroke {
    qsizetype index = 0;
    QRectF bounds;
};

struct RowGroup {
    QVector<SelectedStroke> bodies;
    QVector<SelectedStroke> accessories;
    double minTop = 0.0;
    double maxBottom = 0.0;
    double centerY = 0.0;
    double minLeft = 0.0;
    double maxRight = 0.0;

    void recomputeBounds() {
        if (bodies.isEmpty() && accessories.isEmpty())
            return;
        bool first = true;
        double sumCy = 0.0;
        int count = 0;
        const auto& src = bodies.isEmpty() ? accessories : bodies;
        for (const auto& s : src) {
            sumCy += s.bounds.center().y();
            ++count;
            if (first) {
                minTop = s.bounds.top();
                maxBottom = s.bounds.bottom();
                minLeft = s.bounds.left();
                maxRight = s.bounds.right();
                first = false;
            } else {
                minTop = std::min(minTop, s.bounds.top());
                maxBottom = std::max(maxBottom, s.bounds.bottom());
                minLeft = std::min(minLeft, s.bounds.left());
                maxRight = std::max(maxRight, s.bounds.right());
            }
        }
        centerY = count > 0 ? sumCy / double(count) : 0.0;
    }

    QVector<SelectedStroke> merged() const {
        QVector<SelectedStroke> out;
        out.reserve(bodies.size() + accessories.size());
        out += bodies;
        out += accessories;
        return out;
    }
};

struct LetterCluster {
    QVector<qsizetype> indices;
    QVector<qsizetype> crossbarIndices; // Barras horizontales de 't', 'f', 'ñ', '=', '-'
    QVector<qsizetype> dotIndices;      // Puntos/tildes/diéresis de 'i', 'j', 'á'..'ú', '?', '!', ':'
    QRectF coreBounds;
    QRectF fullBounds;
    bool isPunctuation = false;
    bool isMidOperator = false;
    bool isDescender = false;
};

struct RowMetrics {
    bool valid = false;
    double targetXHeight = 0.0;
    double targetTallHeight = 0.0;
    double targetBaselineY = 0.0;
    double globalStemSlope = 0.0;
};

bool isInkStroke(const Stroke& s) {
    return !s.points.isEmpty() && s.tool != ToolType::Highlighter && s.tool != ToolType::Laser;
}

void invalidateStrokeCache(Stroke& stroke) {
    stroke.cachedPath = QPainterPath{};
    stroke.cachedShapeHash = 0;
}

double medianValue(QVector<double> values) {
    if (values.isEmpty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const qsizetype mid = values.size() / 2;
    return (values.size() % 2) ? values[mid] : (values[mid - 1] + values[mid]) * 0.5;
}

bool isClosedLoopStroke(const Stroke& stroke, const QRectF& b, double scale = 1.0) {
    if (stroke.points.size() < 6)
        return false;
    const QPointF firstPt(stroke.points.front().x, stroke.points.front().y);
    const QPointF lastPt(stroke.points.back().x, stroke.points.back().y);
    return std::hypot(firstPt.x() - lastPt.x(), firstPt.y() - lastPt.y())
           <= std::max(4.5 * scale, std::min(b.width(), b.height()) * 0.38);
}

// Paso 1: Suavizado caligráfico sin encogimiento (Taubin λ/μ + guarda bilateral de esquinas).
bool smoothStrokeTaubin(Stroke& stroke, QRectF& bounds, double baseH) {
    const qsizetype n = stroke.points.size();
    const QRectF origB = bounds;
    const bool isTinyDot = std::max(origB.width(), origB.height()) <= baseH * 0.36;
    if (n < 4 || isTinyDot)
        return false;

    const bool isClosedLoop = isClosedLoopStroke(stroke, origB);

    QVector<StrokePoint> working = stroke.points;
    constexpr double kPasses[3] = {0.26, -0.15, 0.16};
    for (double baseWeight : kPasses) {
        QVector<StrokePoint> nextPts = working;
        for (qsizetype i = 1; i + 1 < n; ++i) {
            const auto& prev = working[i - 1];
            const auto& curr = working[i];
            const auto& next = working[i + 1];
            const QPointF v1(curr.x - prev.x, curr.y - prev.y);
            const QPointF v2(next.x - curr.x, next.y - curr.y);
            const double l1 = std::hypot(v1.x(), v1.y());
            const double l2 = std::hypot(v2.x(), v2.y());
            double cornerGuard = 1.0;
            if (l1 > 0.15 && l2 > 0.15) {
                const double cosAngle = (v1.x() * v2.x() + v1.y() * v2.y()) / (l1 * l2);
                if (cosAngle < 0.05) {
                    cornerGuard = 0.04;
                } else if (cosAngle < 0.45) {
                    cornerGuard = 0.28;
                } else if (cosAngle < 0.75) {
                    cornerGuard = 0.72;
                }
            }
            const double w = baseWeight * cornerGuard;
            const double lapX = 0.5 * (prev.x + next.x) - curr.x;
            const double lapY = 0.5 * (prev.y + next.y) - curr.y;
            nextPts[i].x = curr.x + w * lapX;
            nextPts[i].y = curr.y + w * lapY;
            if (baseWeight > 0.0) {
                nextPts[i].pressure = std::clamp(
                    curr.pressure * 0.56 + (prev.pressure + next.pressure) * 0.22, 0.04, 1.0);
            }
        }
        working = std::move(nextPts);
    }

    if (isClosedLoop && n >= 6) {
        const QPointF gap(working.front().x - working.back().x,
                          working.front().y - working.back().y);
        working.back().x += gap.x() * 0.45;
        working.back().y += gap.y() * 0.45;
    }

    double maxDelta = 0.0;
    for (qsizetype i = 0; i < n; ++i) {
        maxDelta = std::max(maxDelta, std::abs(working[i].x - stroke.points[i].x));
        maxDelta = std::max(maxDelta, std::abs(working[i].y - stroke.points[i].y));
    }
    if (maxDelta <= 1e-4)
        return false;

    stroke.points = std::move(working);
    invalidateStrokeCache(stroke);
    stroke.bounds = computeBounds(stroke.points, stroke.size * 0.7);
    bounds = computeBounds(stroke.points);
    return true;
}

bool isAccessoryStroke(const SelectedStroke& item, double baseH) {
    const double w = item.bounds.width();
    const double h = item.bounds.height();
    return (std::max(w, h) <= baseH * 0.38)
           || (w > h * 1.80 && h <= baseH * 0.45);
}

// Agrupación de renglones en dos fases: cuerpos primero, diacríticos/barras después.
QVector<RowGroup> splitIntoRowsTwoPhase(const QVector<SelectedStroke>& selected, double baseH) {
    QVector<SelectedStroke> bodies;
    QVector<SelectedStroke> accessories;
    bodies.reserve(selected.size());
    for (const auto& item : selected) {
        if (isAccessoryStroke(item, baseH))
            accessories.append(item);
        else
            bodies.append(item);
    }

    if (bodies.isEmpty()) {
        RowGroup single;
        single.accessories = accessories;
        single.recomputeBounds();
        return {single};
    }

    std::stable_sort(bodies.begin(), bodies.end(), [](const SelectedStroke& a, const SelectedStroke& b) {
        return a.bounds.center().y() < b.bounds.center().y();
    });

    QVector<RowGroup> rows;
    for (const auto& item : bodies) {
        qsizetype bestRow = -1;
        double bestDist = 1e9;
        for (qsizetype i = 0; i < rows.size(); ++i) {
            const auto& r = rows[i];
            const double dist = std::abs(item.bounds.center().y() - r.centerY);
            const double overlapY = std::min(r.maxBottom, item.bounds.bottom())
                                  - std::max(r.minTop, item.bounds.top());
            const bool verticalMatch = dist <= baseH * 1.15
                                    || overlapY >= std::min(r.maxBottom - r.minTop, item.bounds.height()) * 0.35;
            if (verticalMatch && dist < bestDist) {
                bestDist = dist;
                bestRow = i;
            }
        }
        if (bestRow >= 0) {
            rows[bestRow].bodies.append(item);
            rows[bestRow].recomputeBounds();
        } else {
            RowGroup g;
            g.bodies.append(item);
            g.recomputeBounds();
            rows.append(std::move(g));
        }
    }

    // Fase 2: adjuntar puntos de i/j, tildes españolas (´), virgulillas (~), diéresis y barras.
    for (const auto& acc : accessories) {
        const double accCy = acc.bounds.center().y();
        const double accCx = acc.bounds.center().x();
        qsizetype bestRow = -1;
        double bestScore = 1e9;
        for (qsizetype i = 0; i < rows.size(); ++i) {
            const auto& r = rows[i];
            const double rowH = std::max(baseH, r.maxBottom - r.minTop);
            const bool inVertBand = (accCy >= r.minTop - rowH * 0.95)
                                 && (accCy <= r.maxBottom + rowH * 0.40);
            if (!inVertBand)
                continue;
            const double dxEdge = std::max({0.0, r.minLeft - acc.bounds.right(), acc.bounds.left() - r.maxRight});
            if (dxEdge > baseH * 1.4)
                continue;
            // Preferir el renglón más cercano verticalmente a su cuerpo (o ligeramente debajo del acento).
            const double dy = (accCy < r.minTop)
                ? (r.minTop - accCy) * 0.85
                : (accCy > r.maxBottom ? (accCy - r.maxBottom) * 1.25 : std::abs(accCy - r.centerY) * 0.35);
            const double score = dy + dxEdge * 0.5;
            // Empate entre el renglón de abajo y el de arriba: las tildes van sobre el renglón de abajo.
            Q_UNUSED(accCx);
            if (score < bestScore) {
                bestScore = score;
                bestRow = i;
            }
        }
        if (bestRow < 0) {
            // Respaldo: renglón más cercano verticalmente.
            double minDy = 1e9;
            for (qsizetype i = 0; i < rows.size(); ++i) {
                const double dy = std::abs(accCy - rows[i].centerY);
                if (dy < minDy) {
                    minDy = dy;
                    bestRow = i;
                }
            }
        }
        if (bestRow >= 0)
            rows[bestRow].accessories.append(acc);
    }

    std::stable_sort(rows.begin(), rows.end(), [](const RowGroup& a, const RowGroup& b) {
        return a.centerY < b.centerY;
    });
    return rows;
}

QVector<LetterCluster> buildRowClusters(QVector<SelectedStroke> row, double baseH) {
    std::stable_sort(row.begin(), row.end(), [](const SelectedStroke& a, const SelectedStroke& b) {
        return a.bounds.left() < b.bounds.left();
    });

    QVector<SelectedStroke> bodyStrokes;
    QVector<SelectedStroke> crossbars;
    QVector<SelectedStroke> dots;
    for (const auto& item : row) {
        const double w = item.bounds.width();
        const double h = item.bounds.height();
        if (std::max(w, h) <= baseH * 0.38) {
            dots.append(item);
        } else if (w > h * 1.80 && h <= baseH * 0.45) {
            crossbars.append(item);
        } else {
            bodyStrokes.append(item);
        }
    }

    QVector<LetterCluster> letters;

    for (const auto& item : bodyStrokes) {
        bool merged = false;
        for (auto& letter : letters) {
            const double overlapX = std::min(letter.coreBounds.right(), item.bounds.right())
                                  - std::max(letter.coreBounds.left(), item.bounds.left());
            const double minW = std::max(1.0, std::min(letter.coreBounds.width(), item.bounds.width()));
            const QRectF unitedCore = letter.coreBounds.united(item.bounds);
            if (overlapX > minW * 0.45 && unitedCore.width() <= baseH * 1.05) {
                letter.indices.append(item.index);
                letter.coreBounds = unitedCore;
                letter.fullBounds = letter.fullBounds.united(item.bounds);
                merged = true;
                break;
            }
        }
        if (!merged) {
            letters.append(
                LetterCluster{{item.index}, {}, {}, item.bounds, item.bounds, false, false, false});
        }
    }

    for (const auto& bar : crossbars) {
        const double barCx = bar.bounds.center().x();
        qsizetype bestLetter = -1;
        double bestDist = 1e9;
        for (qsizetype i = 0; i < letters.size(); ++i) {
            const auto& l = letters[i];
            const bool verticalMatch = (bar.bounds.center().y() >= l.coreBounds.top() - baseH * 0.52)
                                    && (bar.bounds.center().y() <= l.coreBounds.bottom() + baseH * 0.15);
            if (!verticalMatch)
                continue;
            const bool crossesX = (bar.bounds.left() <= l.coreBounds.right() + 5.0)
                               && (bar.bounds.right() >= l.coreBounds.left() - 5.0);
            if (!crossesX)
                continue;
            const double d = std::abs(barCx - l.coreBounds.center().x());
            if (d < bestDist && d <= std::max(baseH * 0.55, l.coreBounds.width() * 0.85)) {
                bestDist = d;
                bestLetter = i;
            }
        }
        if (bestLetter >= 0) {
            auto& target = letters[bestLetter];
            target.indices.append(bar.index);
            target.crossbarIndices.append(bar.index);
            target.fullBounds = target.fullBounds.united(bar.bounds);
            if (target.indices.size() == 2 && target.crossbarIndices.size() == 1
                && target.coreBounds.width() <= target.coreBounds.height() * 0.45) {
                const double barRelY = (bar.bounds.center().y() - target.coreBounds.top())
                                     / std::max(1.0, target.coreBounds.height());
                const double ratioWH = bar.bounds.width() / std::max(1.0, target.coreBounds.height());
                if (barRelY >= 0.28 && barRelY <= 0.74 && ratioWH >= 0.55 && ratioWH <= 1.75) {
                    target.isMidOperator = true;
                    target.coreBounds = target.fullBounds;
                }
            }
        } else {
            bool mergedOp = false;
            for (auto& l : letters) {
                if (!l.isMidOperator)
                    continue;
                const double overlapX = std::min(l.coreBounds.right(), bar.bounds.right())
                                      - std::max(l.coreBounds.left(), bar.bounds.left());
                const double minW = std::max(1.0, std::min(l.coreBounds.width(), bar.bounds.width()));
                if (overlapX > minW * 0.35) {
                    l.indices.append(bar.index);
                    l.crossbarIndices.append(bar.index);
                    l.coreBounds = l.coreBounds.united(bar.bounds);
                    l.fullBounds = l.coreBounds.united(bar.bounds);
                    mergedOp = true;
                    break;
                }
            }
            if (!mergedOp) {
                letters.append(
                    LetterCluster{{bar.index}, {bar.index}, {}, bar.bounds, bar.bounds, false, true, false});
            }
        }
    }

    for (const auto& dot : dots) {
        const double dotCx = dot.bounds.center().x();
        bool isDegreeMark = false;
        for (qsizetype i = 0; i < letters.size(); ++i) {
            if (letters[i].isMidOperator || letters[i].isPunctuation)
                continue;
            const QRectF& lb = letters[i].coreBounds;
            const double dxRight = dot.bounds.left() - lb.right();
            const double dyTop = dot.bounds.center().y() - lb.top();
            if (dxRight >= -lb.width() * 0.25 && dxRight <= baseH * 0.55
                && dyTop >= -baseH * 0.35 && dyTop <= lb.height() * 0.42) {
                isDegreeMark = true;
                break;
            }
        }
        if (isDegreeMark) {
            letters.append(
                LetterCluster{{dot.index}, {}, {dot.index}, dot.bounds, dot.bounds, true, false, false});
            continue;
        }

        qsizetype bestLetter = -1;
        double bestDist = 1e9;
        for (qsizetype i = 0; i < letters.size(); ++i) {
            if (letters[i].isMidOperator)
                continue;
            const double d = std::abs(dotCx - letters[i].coreBounds.center().x());
            const double maxReach = std::max(baseH * 0.45, letters[i].coreBounds.width() * 0.72);
            if (d <= maxReach && d < bestDist) {
                bestDist = d;
                bestLetter = i;
            }
        }
        if (bestLetter >= 0) {
            auto& target = letters[bestLetter];
            target.indices.append(dot.index);
            target.dotIndices.append(dot.index);
            if (dot.bounds.center().y() > target.coreBounds.bottom() - 2.0) {
                target.coreBounds = target.coreBounds.united(dot.bounds);
                target.isPunctuation = true;
            }
            target.fullBounds = target.fullBounds.united(dot.bounds);
        } else {
            letters.append(
                LetterCluster{{dot.index}, {}, {dot.index}, dot.bounds, dot.bounds, true, false, false});
        }
    }

    std::stable_sort(letters.begin(), letters.end(), [](const LetterCluster& a, const LetterCluster& b) {
        return a.coreBounds.left() < b.coreBounds.left();
    });
    return letters;
}

bool isDescenderCluster(const LetterCluster& l,
                        const QVector<Stroke>& strokes,
                        double roughBaselineY,
                        double roughXTopY,
                        double targetXHeight) {
    if (l.isMidOperator || l.isPunctuation)
        return false;
    const double h = l.coreBounds.height();
    const bool dropsBelowBaseline = (l.coreBounds.bottom() > roughBaselineY + targetXHeight * 0.20)
                                 && (l.coreBounds.top() > roughBaselineY - targetXHeight * 1.28);
    if (dropsBelowBaseline)
        return true;

    if (h > targetXHeight * 1.22 && l.coreBounds.top() >= roughXTopY - targetXHeight * 0.30) {
        int topHalfPts = 0;
        int botHalfPts = 0;
        double topMinX = 1e9, topMaxX = -1e9;
        double botMinX = 1e9, botMaxX = -1e9;
        const double midY = l.coreBounds.center().y();
        for (const qsizetype idx : l.indices) {
            if (l.dotIndices.contains(idx))
                continue;
            for (const auto& pt : strokes[idx].points) {
                if (pt.y <= midY) {
                    ++topHalfPts;
                    topMinX = std::min(topMinX, pt.x);
                    topMaxX = std::max(topMaxX, pt.x);
                } else {
                    ++botHalfPts;
                    botMinX = std::min(botMinX, pt.x);
                    botMaxX = std::max(botMaxX, pt.x);
                }
            }
        }
        const double topW = (topMaxX > topMinX) ? (topMaxX - topMinX) : 0.0;
        const double botW = (botMaxX > botMinX) ? (botMaxX - botMinX) : 0.0;
        if (topW > botW * 1.28 && topHalfPts > botHalfPts)
            return true;
    }
    return false;
}

RowMetrics analyzeRowMetrics(QVector<LetterCluster>& letters,
                             const QVector<Stroke>& strokes,
                             double baseH,
                             qsizetype rowCount) {
    qsizetype nonPunctCount = 0;
    for (const auto& l : letters) {
        if (!l.isPunctuation)
            ++nonPunctCount;
    }
    if (nonPunctCount <= 1 && rowCount == 1)
        return {};

    QVector<double> bodyHeights;
    for (const auto& l : letters) {
        if (!l.isPunctuation && !l.isMidOperator && l.coreBounds.height() >= baseH * 0.35)
            bodyHeights.append(l.coreBounds.height());
    }
    if (bodyHeights.isEmpty())
        return {};

    std::sort(bodyHeights.begin(), bodyHeights.end());
    QVector<double> shortHalf;
    const qsizetype halfCount = std::max<qsizetype>(1, (bodyHeights.size() + 1) / 2);
    for (qsizetype i = 0; i < halfCount; ++i)
        shortHalf.append(bodyHeights[i]);
    const double targetXHeight = medianValue(shortHalf);

    QVector<double> tallSamples;
    for (double h : bodyHeights) {
        if (h > targetXHeight * 1.32)
            tallSamples.append(h);
    }
    const double targetTallHeight = tallSamples.isEmpty()
        ? targetXHeight * 1.62
        : medianValue(tallSamples);

    QVector<double> shortBottoms;
    QVector<double> shortTops;
    QVector<double> allBottoms;
    for (const auto& l : letters) {
        if (l.isMidOperator || l.isPunctuation)
            continue;
        allBottoms.append(l.coreBounds.bottom());
        if (l.coreBounds.height() <= targetXHeight * 1.28) {
            shortBottoms.append(l.coreBounds.bottom());
            shortTops.append(l.coreBounds.top());
        }
    }
    if (allBottoms.isEmpty())
        return {};

    const double roughBaselineY = shortBottoms.isEmpty()
        ? medianValue(allBottoms)
        : medianValue(shortBottoms);
    const double roughXTopY = shortTops.isEmpty()
        ? (roughBaselineY - targetXHeight)
        : medianValue(shortTops);

    struct BaselineSample {
        double x;
        double y;
    };
    QVector<BaselineSample> cleanBaselineSamples;
    QVector<double> cleanBottoms;
    for (auto& l : letters) {
        if (l.isMidOperator || l.isPunctuation)
            continue;
        l.isDescender = isDescenderCluster(l, strokes, roughBaselineY, roughXTopY, targetXHeight);
        if (!l.isDescender) {
            cleanBottoms.append(l.coreBounds.bottom());
            cleanBaselineSamples.append({l.coreBounds.center().x(), l.coreBounds.bottom()});
        }
    }

    double targetBaselineY = cleanBottoms.isEmpty() ? roughBaselineY : medianValue(cleanBottoms);
    if (cleanBaselineSamples.size() >= 3) {
        const double spanX = cleanBaselineSamples.back().x - cleanBaselineSamples.front().x;
        if (spanX > targetXHeight * 1.8) {
            double sumX = 0.0, sumY = 0.0;
            for (const auto& s : cleanBaselineSamples) {
                sumX += s.x;
                sumY += s.y;
            }
            const double meanX = sumX / double(cleanBaselineSamples.size());
            const double meanY = sumY / double(cleanBaselineSamples.size());
            double num = 0.0, den = 0.0;
            for (const auto& s : cleanBaselineSamples) {
                num += (s.x - meanX) * (s.y - meanY);
                den += (s.x - meanX) * (s.x - meanX);
            }
            const double slope = (den > 1e-4) ? (num / den) : 0.0;
            if (std::abs(slope) > 0.025 && std::abs(slope) < 0.35) {
                const double anchorX = cleanBaselineSamples.front().x + spanX * 0.25;
                const double regressedY = meanY + slope * (anchorX - meanX);
                targetBaselineY = 0.55 * targetBaselineY + 0.45 * regressedY;
            }
        }
    }

    QVector<double> stemSlopes;
    for (const auto& l : letters) {
        if (l.isPunctuation || l.isMidOperator)
            continue;
        for (const qsizetype idx : l.indices) {
            if (l.crossbarIndices.contains(idx) || l.dotIndices.contains(idx))
                continue;
            const auto& stroke = strokes[idx];
            const QRectF sb = computeBounds(stroke.points);
            if (sb.height() > targetXHeight * 0.85 && sb.width() < sb.height() * 0.55
                && stroke.points.size() >= 4) {
                double sumY = 0.0, sumX = 0.0;
                for (const auto& pt : stroke.points) {
                    sumX += pt.x;
                    sumY += pt.y;
                }
                const double mx = sumX / double(stroke.points.size());
                const double my = sumY / double(stroke.points.size());
                double num = 0.0, den = 0.0;
                for (const auto& pt : stroke.points) {
                    num += (pt.y - my) * (pt.x - mx);
                    den += (pt.y - my) * (pt.y - my);
                }
                if (den > 12.0) {
                    const double sl = num / den;
                    if (std::abs(sl) < 0.32)
                        stemSlopes.append(sl);
                }
            }
        }
    }
    const double globalStemSlope = stemSlopes.isEmpty() ? 0.0 : medianValue(stemSlopes);

    return {true, targetXHeight, targetTallHeight, targetBaselineY, globalStemSlope};
}

bool alignAndDeskewRow(QVector<LetterCluster>& letters,
                       QVector<Stroke>& strokes,
                       const RowMetrics& metrics,
                       bool preserveNaturalSlant) {
    bool changed = false;
    const double targetSlant = preserveNaturalSlant
        ? std::clamp(metrics.globalStemSlope, -0.24, 0.24)
        : 0.0;

    for (auto& l : letters) {
        if (l.isPunctuation) {
            if (l.coreBounds.height() > metrics.targetXHeight * 0.80) {
                const double dy = (metrics.targetBaselineY - l.coreBounds.bottom()) * 0.90;
                if (std::abs(dy) > 0.15) {
                    for (const qsizetype idx : l.indices) {
                        auto& stroke = strokes[idx];
                        for (auto& pt : stroke.points)
                            pt.y += dy;
                        invalidateStrokeCache(stroke);
                        stroke.bounds = computeBounds(stroke.points, stroke.size * 0.7);
                        changed = true;
                    }
                    l.coreBounds.translate(0.0, dy);
                    l.fullBounds.translate(0.0, dy);
                }
            }
            continue;
        }

        const double h = l.coreBounds.height();
        const bool isTall = !l.isMidOperator && !l.isDescender && (h > metrics.targetXHeight * 1.32);

        double dy = 0.0;
        double sy = 1.0;
        double anchorY = metrics.targetBaselineY;

        if (l.isMidOperator) {
            dy = (metrics.targetBaselineY - metrics.targetXHeight * 0.48) - l.coreBounds.center().y();
        } else if (l.isDescender) {
            const double targetTop = metrics.targetBaselineY - metrics.targetXHeight;
            dy = (targetTop - l.coreBounds.top()) * 0.94;
            anchorY = targetTop;
        } else {
            dy = (metrics.targetBaselineY - l.coreBounds.bottom()) * 0.95;
            anchorY = metrics.targetBaselineY;
            const double idealH = isTall ? metrics.targetTallHeight : metrics.targetXHeight;
            if (h > 1.5) {
                const double rawSy = idealH / h;
                sy = std::clamp(1.0 + (rawSy - 1.0) * 0.55, 0.76, 1.28);
            }
        }

        const double newCoreTop = l.isDescender
            ? (l.coreBounds.top() + dy)
            : (anchorY + (l.coreBounds.top() + dy - anchorY) * sy);
        const double topShift = newCoreTop - l.coreBounds.top();

        bool letterMoved = false;
        for (const qsizetype idx : l.indices) {
            auto& stroke = strokes[idx];
            const QRectF sb = computeBounds(stroke.points);
            const bool isBar = l.crossbarIndices.contains(idx);
            const bool isDot = l.dotIndices.contains(idx);

            double deskewSlope = 0.0;
            if (!isBar && !isDot && (sb.height() > metrics.targetXHeight * 0.90 || l.isMidOperator)
                && sb.width() < sb.height() * 0.52 && stroke.points.size() >= 4) {
                double sumY = 0.0, sumX = 0.0;
                for (const auto& pt : stroke.points) {
                    sumX += pt.x;
                    sumY += pt.y;
                }
                const double mx = sumX / double(stroke.points.size());
                const double my = sumY / double(stroke.points.size());
                double num = 0.0, den = 0.0;
                for (const auto& pt : stroke.points) {
                    num += (pt.y - my) * (pt.x - mx);
                    den += (pt.y - my) * (pt.y - my);
                }
                if (den > 8.0) {
                    const double rawSlope = num / den;
                    if (std::abs(rawSlope) < 0.34) {
                        if (preserveNaturalSlant && !l.isMidOperator)
                            deskewSlope = (rawSlope - targetSlant) * 0.55;
                        else
                            deskewSlope = rawSlope * (l.isMidOperator ? 0.72 : 0.58);
                    }
                }
            } else if (!preserveNaturalSlant && !isBar && !isDot && !l.isMidOperator
                       && std::abs(metrics.globalStemSlope) > 0.04) {
                deskewSlope = metrics.globalStemSlope * 0.32;
            }

            double barLevelCy = sb.center().y() + dy;
            barLevelCy = anchorY + (barLevelCy - anchorY) * sy;
            const double baseRefY = sb.bottom() + dy;

            QVector<StrokePoint> nextPts = stroke.points;
            double maxDelta = 0.0;
            for (auto& pt : nextPts) {
                const double origX = pt.x;
                const double origY = pt.y;
                const double shiftedY = origY + dy;
                if (isDot) {
                    pt.y += (origY < l.coreBounds.center().y()) ? topShift : dy;
                } else if (isBar) {
                    const double scaledY = anchorY + (shiftedY - anchorY) * sy;
                    pt.y = scaledY * 0.35 + barLevelCy * 0.65;
                } else {
                    pt.y = anchorY + (shiftedY - anchorY) * sy;
                    if (std::abs(deskewSlope) > 1e-4)
                        pt.x -= (pt.y - baseRefY) * deskewSlope;
                }
                maxDelta = std::max(maxDelta, std::abs(pt.x - origX));
                maxDelta = std::max(maxDelta, std::abs(pt.y - origY));
            }
            if (maxDelta > 1e-4) {
                stroke.points = std::move(nextPts);
                invalidateStrokeCache(stroke);
                stroke.bounds = computeBounds(stroke.points, stroke.size * 0.7);
                letterMoved = true;
                changed = true;
            }
        }

        if (letterMoved) {
            QRectF newCore, newFull;
            bool firstFull = true, firstCore = true;
            for (const qsizetype idx : l.indices) {
                const QRectF sb = computeBounds(strokes[idx].points);
                newFull = firstFull ? sb : newFull.united(sb);
                firstFull = false;
                if (!l.crossbarIndices.contains(idx) && !l.dotIndices.contains(idx)) {
                    newCore = firstCore ? sb : newCore.united(sb);
                    firstCore = false;
                }
            }
            l.fullBounds = newFull;
            l.coreBounds = firstCore ? newFull : newCore;
        }
    }

    return changed;
}

bool tightenRowSpacing(QVector<LetterCluster>& letters,
                       QVector<Stroke>& strokes,
                       const RowMetrics& metrics,
                       double scale) {
    if (letters.size() < 2)
        return false;

    const double wordBreakGap = std::max(metrics.targetXHeight * 0.48, 13.0 * scale);
    const double minOpGap = std::clamp(metrics.targetXHeight * 0.24, 6.0 * scale, 16.0 * scale);
    QVector<double> intraGaps;
    for (qsizetype i = 1; i < letters.size(); ++i) {
        if (letters[i].isMidOperator || letters[i - 1].isMidOperator)
            continue;
        const double g = letters[i].coreBounds.left() - letters[i - 1].coreBounds.right();
        if (g >= -2.0 && g < wordBreakGap)
            intraGaps.append(std::max(0.0, g));
    }
    const double naturalIntraGap = intraGaps.isEmpty()
        ? 2.0
        : std::clamp(medianValue(intraGaps), 0.5, metrics.targetXHeight * 0.14);

    bool changed = false;
    double cumulativeShiftX = 0.0;
    double prevOriginalRight = letters[0].fullBounds.right();
    double prevOriginalCoreRight = letters[0].coreBounds.right();
    double prevShiftedCoreRight = letters[0].coreBounds.right();

    for (qsizetype i = 1; i < letters.size(); ++i) {
        const bool touchesOperator = letters[i].isMidOperator || letters[i - 1].isMidOperator;
        const double rawFullGap = letters[i].fullBounds.left() - prevOriginalRight;
        const double rawCoreGap = letters[i].coreBounds.left() - prevOriginalCoreRight;
        prevOriginalRight = letters[i].fullBounds.right();
        prevOriginalCoreRight = letters[i].coreBounds.right();

        double dx = cumulativeShiftX;
        if (!touchesOperator && rawCoreGap >= wordBreakGap) {
            const double shiftedCoreGap = letters[i].coreBounds.left() - prevShiftedCoreRight;
            if (shiftedCoreGap < wordBreakGap - 0.15) {
                dx = wordBreakGap - shiftedCoreGap;
                cumulativeShiftX = dx;
            } else {
                dx = 0.0;
                cumulativeShiftX = 0.0;
            }
        } else if (touchesOperator) {
            if (rawFullGap < minOpGap) {
                const double breathe = minOpGap - rawFullGap;
                dx += breathe;
                cumulativeShiftX += breathe;
            }
        } else if (!letters[i].isPunctuation && rawCoreGap > naturalIntraGap + 3.0) {
            const double targetGap = naturalIntraGap + (rawCoreGap - naturalIntraGap) * 0.35;
            const double tighten = targetGap - rawCoreGap;
            dx += tighten;
            cumulativeShiftX += tighten;
        }

        if (std::abs(dx) > 0.15) {
            for (const qsizetype idx : letters[i].indices) {
                auto& stroke = strokes[idx];
                for (auto& pt : stroke.points)
                    pt.x += dx;
                invalidateStrokeCache(stroke);
                stroke.bounds = computeBounds(stroke.points, stroke.size * 0.7);
                changed = true;
            }
            letters[i].coreBounds.translate(dx, 0.0);
            letters[i].fullBounds.translate(dx, 0.0);
        }
        prevShiftedCoreRight = letters[i].coreBounds.right();
    }

    return changed;
}

double snapBaselineToStep(double baselineY, double step) {
    if (!(step > 0.0))
        return baselineY;
    const double nearest = std::round(baselineY / step) * step;
    const double diff = nearest - baselineY;
    if (std::abs(diff) <= step * 0.38)
        return baselineY + diff * 0.88;
    return baselineY;
}

bool enforceVerticalRhythm(const QVector<QVector<qsizetype>>& rowStrokeIndices,
                           const QVector<double>& rowBaselines,
                           const QVector<double>& rowXHeights,
                           QVector<Stroke>& strokes,
                           double scale) {
    if (rowStrokeIndices.size() < 2)
        return false;
    bool changed = false;
    double prevBaseline = rowBaselines[0];
    double prevBottom = -1e9;
    for (const qsizetype idx : rowStrokeIndices[0])
        prevBottom = std::max(prevBottom, strokes[idx].bounds.bottom());

    for (qsizetype r = 1; r < rowStrokeIndices.size(); ++r) {
        double curTop = 1e9;
        double curBottom = -1e9;
        for (const qsizetype idx : rowStrokeIndices[r]) {
            curTop = std::min(curTop, strokes[idx].bounds.top());
            curBottom = std::max(curBottom, strokes[idx].bounds.bottom());
        }
        const double xH = std::max(2.5 * scale, rowXHeights[r]);
        const double minBaselineGap = xH * 1.55;
        const double curBaseline = rowBaselines[r];
        double pushY = 0.0;
        if (curBaseline - prevBaseline < minBaselineGap)
            pushY = std::max(pushY, minBaselineGap - (curBaseline - prevBaseline));
        if (curTop < prevBottom + 2.0 * scale)
            pushY = std::max(pushY, (prevBottom + 3.0 * scale) - curTop);
        pushY = std::min(pushY, xH * 1.2);
        if (pushY > 0.5 * scale) {
            for (const qsizetype idx : rowStrokeIndices[r]) {
                auto& s = strokes[idx];
                for (auto& pt : s.points)
                    pt.y += pushY;
                invalidateStrokeCache(s);
                s.bounds = computeBounds(s.points, s.size * 0.7);
            }
            curBottom += pushY;
            prevBaseline = curBaseline + pushY;
            changed = true;
        } else {
            prevBaseline = curBaseline;
        }
        prevBottom = curBottom;
    }
    return changed;
}

} // namespace

bool looksLikeHandwritingStrokes(const QVector<Stroke>& strokes,
                                 const QSet<QString>& ids,
                                 double worldPerScreenPx) {
    const double s = std::max(0.05, worldPerScreenPx);
    QVector<QRectF> boxes;
    QVector<double> heights;
    int closedGiantCount = 0;
    for (const auto& st : strokes) {
        if (!ids.contains(st.id) || !isInkStroke(st))
            continue;
        const QRectF b = computeBounds(st.points);
        boxes.append(b);
        if (b.height() > std::max(0.35, 1.8 * s))
            heights.append(b.height());
        if (isClosedLoopStroke(st, b, s) && std::max(b.width(), b.height()) > 220.0 * s)
            ++closedGiantCount;
    }
    if (boxes.isEmpty())
        return false;

    const qsizetype count = boxes.size();
    if (count == 1) {
        const QRectF& b = boxes.front();
        if ((b.width() > b.height() * 8.0 && b.width() > 140.0 * s)
            || (b.height() > b.width() * 8.0 && b.height() > 140.0 * s)) {
            return false;
        }
    }
    if (count < 3 && closedGiantCount > 0)
        return false;
    if (count < 3) {
        for (const QRectF& b : boxes) {
            if (std::max(b.width(), b.height()) > 220.0 * s && b.height() > 60.0 * s)
                return false;
        }
    }

    if (heights.isEmpty())
        return false;
    const double medH = medianValue(heights);
    if (medH < std::max(0.6, 2.0 * s) || medH > 180.0 * s)
        return false;

    int hugeVertCount = 0;
    for (const QRectF& b : boxes) {
        if (b.height() > std::max(220.0 * s, medH * 5.0))
            ++hugeVertCount;
    }
    if (hugeVertCount > 0 && hugeVertCount * 2 >= count)
        return false;

    return true;
}

bool refineHandwritingStrokes(QVector<Stroke>& strokes,
                              const QSet<QString>& ids,
                              const HandwritingRefinerOptions& opts) {
    const double s = std::max(0.05, opts.worldPerScreenPx);
    if (opts.skipDrawings && !looksLikeHandwritingStrokes(strokes, ids, s))
        return false;

    QVector<SelectedStroke> selected;
    QVector<double> allHeights;
    for (qsizetype i = 0; i < strokes.size(); ++i) {
        if (ids.contains(strokes[i].id) && isInkStroke(strokes[i])) {
            const QRectF b = computeBounds(strokes[i].points);
            selected.append({i, b});
            if (b.height() > std::max(0.35, 1.8 * s))
                allHeights.append(b.height());
        }
    }
    if (selected.isEmpty())
        return false;

    QVector<Stroke> result = strokes;
    bool changed = false;
    const double baseH = std::clamp(allHeights.isEmpty() ? 24.0 * s : medianValue(allHeights),
                                    std::max(1.0, 3.0 * s),
                                    std::max(160.0, 160.0 * s));

    for (auto& item : selected) {
        if (smoothStrokeTaubin(result[item.index], item.bounds, baseH))
            changed = true;
    }

    auto rows = splitIntoRowsTwoPhase(selected, baseH);
    QVector<QVector<LetterCluster>> rowLetters;
    QVector<RowMetrics> rowMetrics;
    rowLetters.reserve(rows.size());
    rowMetrics.reserve(rows.size());

    QVector<double> validXHeights;
    QVector<double> validTallHeights;
    for (const auto& rowGroup : rows) {
        auto rowItems = rowGroup.merged();
        auto letters = buildRowClusters(std::move(rowItems), baseH);
        RowMetrics metrics = analyzeRowMetrics(letters, result, baseH, rows.size());
        if (metrics.valid) {
            validXHeights.append(metrics.targetXHeight);
            validTallHeights.append(metrics.targetTallHeight);
        }
        rowLetters.append(std::move(letters));
        rowMetrics.append(metrics);
    }

    if (validXHeights.size() >= 2) {
        const double blockMedX = medianValue(validXHeights);
        const double blockMedTall = medianValue(validTallHeights);
        for (auto& metrics : rowMetrics) {
            if (!metrics.valid || blockMedX <= 0.0)
                continue;
            if (metrics.targetXHeight >= blockMedX / 1.55
                && metrics.targetXHeight <= blockMedX * 1.55) {
                metrics.targetXHeight = 0.30 * metrics.targetXHeight + 0.70 * blockMedX;
                metrics.targetTallHeight = 0.30 * metrics.targetTallHeight + 0.70 * blockMedTall;
            }
        }
    }

    QVector<QVector<qsizetype>> rowIndices;
    QVector<double> rowBaselines;
    QVector<double> rowXHeights;
    for (qsizetype r = 0; r < rowLetters.size(); ++r) {
        RowMetrics metrics = rowMetrics[r];
        if (!metrics.valid)
            continue;
        if (opts.snapToPaperLines && opts.paperStepWorld > 0.0)
            metrics.targetBaselineY = snapBaselineToStep(metrics.targetBaselineY, opts.paperStepWorld);
        if (alignAndDeskewRow(rowLetters[r], result, metrics, opts.preserveNaturalSlant))
            changed = true;
        if (tightenRowSpacing(rowLetters[r], result, metrics, s))
            changed = true;

        QVector<qsizetype> idxs;
        for (const auto& l : rowLetters[r])
            idxs += l.indices;
        rowIndices.append(std::move(idxs));
        rowBaselines.append(metrics.targetBaselineY);
        rowXHeights.append(metrics.targetXHeight);
    }

    if (!opts.snapToPaperLines && rowIndices.size() >= 2) {
        if (enforceVerticalRhythm(rowIndices, rowBaselines, rowXHeights, result, s))
            changed = true;
    }

    if (changed)
        strokes = std::move(result);
    return changed;
}

} // namespace finily
