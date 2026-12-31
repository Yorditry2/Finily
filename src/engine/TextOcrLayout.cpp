#include "TextOcrEngine.h"
#include "TextOcrInternal.h"

#include "HandwritingRefiner.h"
#include "InkEngine.h"
#include "SmartCalc.h"
#include "core/Utils.h"

#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>

namespace finily {
using namespace text_ocr_detail;

namespace {

struct RowAccumulator {
    QVector<StrokeItem> bodies;
    QVector<StrokeItem> accessories;
    double minTop = 0.0;
    double maxBottom = 0.0;
    double minLeft = 0.0;
    double maxRight = 0.0;
    double centerY = 0.0;

    void recompute() {
        const auto& src = bodies.isEmpty() ? accessories : bodies;
        if (src.isEmpty())
            return;
        bool first = true;
        double sumCy = 0.0;
        for (const auto& it : src) {
            sumCy += it.bounds.center().y();
            if (first) {
                minTop = it.bounds.top();
                maxBottom = it.bounds.bottom();
                minLeft = it.bounds.left();
                maxRight = it.bounds.right();
                first = false;
            } else {
                minTop = std::min(minTop, it.bounds.top());
                maxBottom = std::max(maxBottom, it.bounds.bottom());
                minLeft = std::min(minLeft, it.bounds.left());
                maxRight = std::max(maxRight, it.bounds.right());
            }
        }
        centerY = sumCy / double(src.size());
    }
};

// Detecta signos '=' dentro de un grupo (además de detectEqualsSign sobre los últimos trazos)
// para evitar convertir ecuaciones cortas en modo automático.
bool containsEqualsSign(const QVector<Stroke>& allStrokes,
                        const QVector<StrokeItem>& items,
                        double baseH,
                        double worldPerScreenPx) {
    const auto eq = detectEqualsSign(allStrokes, worldPerScreenPx);
    if (eq.found) {
        // Verificar que los dos trazos del '=' pertenezcan al grupo seleccionado.
        bool hasTop = false, hasBot = false;
        for (const auto& it : items) {
            if (it.stroke->id == eq.topStrokeId)
                hasTop = true;
            if (it.stroke->id == eq.bottomStrokeId)
                hasBot = true;
        }
        if (hasTop && hasBot)
            return true;
    }

    if (items.size() > 24)
        return false;

    QVector<QRectF> bars;
    for (const auto& it : items) {
        const double w = it.bounds.width();
        const double h = it.bounds.height();
        if (w >= baseH * 0.25 && w <= baseH * 3.0 && h <= std::max(baseH * 0.35, w * 0.35))
            bars.append(it.bounds);
    }
    for (qsizetype i = 0; i < bars.size(); ++i) {
        for (qsizetype j = i + 1; j < bars.size(); ++j) {
            const QRectF& a = bars[i];
            const QRectF& b = bars[j];
            const double minW = std::min(a.width(), b.width());
            const double maxW = std::max(a.width(), b.width());
            if (minW < maxW * 0.55)
                continue;
            const double overlapX = std::min(a.right(), b.right()) - std::max(a.left(), b.left());
            const double dy = std::abs(a.center().y() - b.center().y());
            if (overlapX >= minW * 0.55 && dy >= baseH * 0.12 && dy <= maxW * 0.75)
                return true;
        }
    }
    return false;
}


double polylineLength(const Stroke& s) {
    double total = 0.0;
    for (qsizetype i = 1; i < s.points.size(); ++i) {
        total += std::hypot(s.points[i].x - s.points[i - 1].x,
                            s.points[i].y - s.points[i - 1].y);
    }
    return total;
}


} // namespace

QVector<OcrParagraphCluster> TextOcrEngine::segmentParagraphLines(const QVector<Stroke>& strokes,
                                                                  const QSet<QString>& selectedIds,
                                                                  bool autoMode,
                                                                  bool skipTrailingEquals,
                                                                  double worldPerScreenPx) {
    const double s = std::max(0.05, worldPerScreenPx);
    QVector<StrokeItem> items;
    QVector<double> heights;
    for (const auto& st : strokes) {
        if (!selectedIds.contains(st.id) || !isInkStroke(st))
            continue;
        const QRectF b = computeBounds(st.points);
        items.append({&st, b});
        if (b.height() > std::max(0.3, 1.5 * s))
            heights.append(b.height());
    }
    if (items.isEmpty())
        return {};

    if (autoMode && !looksLikeHandwritingStrokes(strokes, selectedIds, s))
        return {};

    const double baseH = std::clamp(heights.isEmpty() ? 24.0 * s : medianValue(heights),
                                    std::max(0.8, 2.0 * s), 400.0);
    if (autoMode && skipTrailingEquals && containsEqualsSign(strokes, items, baseH, s))
        return {};

    // Fase 1: separar trazos de cuerpo principal vs puntos/tildes/virgulillas/barras pequeñas.
    QVector<StrokeItem> bodies;
    QVector<StrokeItem> accessories;
    for (const auto& it : items) {
        const double w = it.bounds.width();
        const double h = it.bounds.height();
        if (std::max(w, h) <= baseH * 0.36 || (w > h * 1.80 && h <= baseH * 0.45))
            accessories.append(it);
        else
            bodies.append(it);
    }

    if (bodies.isEmpty()) {
        OcrLineSegment line;
        for (const auto& it : items) {
            line.strokeIds.insert(it.stroke->id);
            line.bounds = line.bounds.isEmpty() ? it.bounds : line.bounds.united(it.bounds);
        }
        line.baselineY = line.bounds.bottom();
        line.medianBodyHeight = line.bounds.height();
        line.xHeight = line.bounds.height();
        line.bodyVisualSpan = line.bounds.height();
        OcrParagraphCluster cluster;
        cluster.lines = {line};
        cluster.strokeIds = line.strokeIds;
        cluster.bounds = line.bounds;
        return {cluster};
    }

    std::stable_sort(bodies.begin(), bodies.end(), [](const StrokeItem& a, const StrokeItem& b) {
        return a.bounds.center().y() < b.bounds.center().y();
    });

    QVector<RowAccumulator> rows;
    for (const auto& it : bodies) {
        qsizetype bestRow = -1;
        double bestDist = 1e9;
        for (qsizetype i = 0; i < rows.size(); ++i) {
            const auto& r = rows[i];
            const double dist = std::abs(it.bounds.center().y() - r.centerY);
            const double overlapY = std::min(r.maxBottom, it.bounds.bottom())
                                  - std::max(r.minTop, it.bounds.top());
            const double minH = std::max(1.0, std::min(r.maxBottom - r.minTop, it.bounds.height()));
            if ((dist <= baseH * 0.95 || overlapY >= minH * 0.40) && dist < bestDist) {
                bestDist = dist;
                bestRow = i;
            }
        }
        if (bestRow >= 0) {
            rows[bestRow].bodies.append(it);
            rows[bestRow].recompute();
        } else {
            RowAccumulator acc;
            acc.bodies.append(it);
            acc.recompute();
            rows.append(std::move(acc));
        }
    }

    // Fase 2: adjuntar tildes (áéíóú), puntos (i/j), virgulilla (ñ) y diéresis a su renglón.
    for (const auto& acc : accessories) {
        const double cy = acc.bounds.center().y();
        qsizetype bestRow = -1;
        double bestScore = 1e9;
        for (qsizetype i = 0; i < rows.size(); ++i) {
            const auto& r = rows[i];
            const double rowH = std::max(baseH, r.maxBottom - r.minTop);
            if (cy < r.minTop - rowH * 0.95 || cy > r.maxBottom + rowH * 0.40)
                continue;
            const double dxEdge = std::max({0.0, r.minLeft - acc.bounds.right(), acc.bounds.left() - r.maxRight});
            if (dxEdge > baseH * 1.5)
                continue;
            const double dy = (cy < r.minTop)
                ? (r.minTop - cy) * 0.85
                : (cy > r.maxBottom ? (cy - r.maxBottom) * 1.25 : std::abs(cy - r.centerY) * 0.35);
            const double score = dy + dxEdge * 0.45;
            if (score < bestScore) {
                bestScore = score;
                bestRow = i;
            }
        }
        if (bestRow >= 0) {
            rows[bestRow].accessories.append(acc);
        } else {
            // Respaldo: renglón más cercano en Y si no se aleja absurdamente.
            double minDy = 1e9;
            for (qsizetype i = 0; i < rows.size(); ++i) {
                const double dy = std::abs(cy - rows[i].centerY);
                if (dy < minDy) {
                    minDy = dy;
                    bestRow = i;
                }
            }
            if (bestRow >= 0)
                rows[bestRow].accessories.append(acc);
        }
    }

    // Dividir cada renglón por huecos horizontales grandes (columnas independientes).
    QVector<OcrLineSegment> segments;
    const double colSplitGap = baseH * 3.6;
    for (const auto& r : rows) {
        QVector<StrokeItem> rowAll = r.bodies;
        rowAll += r.accessories;
        std::stable_sort(rowAll.begin(), rowAll.end(), [](const StrokeItem& a, const StrokeItem& b) {
            return a.bounds.left() < b.bounds.left();
        });

        QVector<QVector<StrokeItem>> chunks;
        double runRight = -1e9;
        for (const auto& it : rowAll) {
            // El guion que abre una lista suele quedar lejos de su texto, pero no es otra columna.
            const bool afterDash = chunks.size() == 1 && chunks.front().size() == 1
                                   && chunks.front().front().bounds.width() >= baseH * 0.5
                                   && chunks.front().front().bounds.height()
                                          <= chunks.front().front().bounds.width() * 0.3;
            const double maxGap = afterDash ? colSplitGap * 1.8 : colSplitGap;
            if (chunks.isEmpty() || it.bounds.left() - runRight > maxGap) {
                chunks.append({it});
                runRight = it.bounds.right();
            } else {
                chunks.back().append(it);
                runRight = std::max(runRight, it.bounds.right());
            }
        }

        for (const auto& chunk : chunks) {
            OcrLineSegment seg;
            QVector<double> bodyBottoms;
            QVector<double> bodyHeights;
            double minBodyTop = 1e9;
            double maxBodyBottom = -1e9;
            for (const auto& it : chunk) {
                seg.strokeIds.insert(it.stroke->id);
                seg.bounds = seg.bounds.isEmpty() ? it.bounds : seg.bounds.united(it.bounds);
                const bool isAcc = std::max(it.bounds.width(), it.bounds.height()) <= baseH * 0.36
                                || (it.bounds.width() > it.bounds.height() * 1.80
                                    && it.bounds.height() <= baseH * 0.45);
                if (!isAcc && it.bounds.height() > 0.5) {
                    bodyBottoms.append(it.bounds.bottom());
                    bodyHeights.append(it.bounds.height());
                    minBodyTop = std::min(minBodyTop, it.bounds.top());
                    maxBodyBottom = std::max(maxBodyBottom, it.bounds.bottom());
                }
            }
            seg.baselineY = bodyBottoms.isEmpty() ? seg.bounds.bottom() : medianValue(bodyBottoms);
            seg.medianBodyHeight = bodyHeights.isEmpty() ? seg.bounds.height() : medianValue(bodyHeights);
            if (bodyHeights.size() >= 3) {
                QVector<double> sortedH = bodyHeights;
                std::sort(sortedH.begin(), sortedH.end());
                const double p25 = sortedH[sortedH.size() / 4];
                const double p90 = sortedH[(sortedH.size() * 9) / 10];
                if (p90 > p25 * 1.32) {
                    QVector<double> lowCluster;
                    for (double h : sortedH) {
                        if (h <= p25 * 1.28)
                            lowCluster.append(h);
                    }
                    seg.xHeight = lowCluster.isEmpty() ? seg.medianBodyHeight : medianValue(lowCluster);
                } else {
                    seg.xHeight = seg.medianBodyHeight;
                }
            } else {
                seg.xHeight = seg.medianBodyHeight;
            }
            seg.bodyVisualSpan = (maxBodyBottom > minBodyTop) ? (maxBodyBottom - minBodyTop) : seg.bounds.height();
            segments.append(std::move(seg));
        }
    }

    const double baselineTie = baseH * 0.25;
    std::stable_sort(segments.begin(), segments.end(), [baselineTie](const OcrLineSegment& a, const OcrLineSegment& b) {
        if (std::abs(a.baselineY - b.baselineY) > baselineTie)
            return a.baselineY < b.baselineY;
        return a.bounds.left() < b.bounds.left();
    });

    // Agrupar renglones consecutivos en párrafos.
    QVector<OcrParagraphCluster> clusters;
    const double maxLineGap = baseH * 3.2;
    const double minLineGap = baseH * 0.5;
    const double maxLeftDelta = baseH * 3.5;
    for (const auto& seg : segments) {
        qsizetype bestCluster = -1;
        double bestGap = 1e9;
        for (qsizetype i = 0; i < clusters.size(); ++i) {
            const auto& c = clusters[i];
            const auto& last = c.lines.last();
            const double dy = seg.baselineY - last.baselineY;
            if (dy < minLineGap || dy > maxLineGap)
                continue;
            const bool horizOverlap = std::min(c.bounds.right(), seg.bounds.right())
                                    >= std::max(c.bounds.left(), seg.bounds.left());
            const bool leftAligned = std::abs(seg.bounds.left() - c.bounds.left()) <= maxLeftDelta;
            if ((horizOverlap || leftAligned) && dy < bestGap) {
                bestGap = dy;
                bestCluster = i;
            }
        }
        if (bestCluster >= 0) {
            auto& c = clusters[bestCluster];
            c.lines.append(seg);
            c.strokeIds.unite(seg.strokeIds);
            c.bounds = c.bounds.united(seg.bounds);
        } else {
            OcrParagraphCluster c;
            c.lines = {seg};
            c.strokeIds = seg.strokeIds;
            c.bounds = seg.bounds;
            clusters.append(std::move(c));
        }
    }

    return clusters;
}

QVector<SuperscriptMark> TextOcrEngine::detectSuperscriptMarks(const QVector<Stroke>& strokes,
                                                                const QSet<QString>& lineStrokeIds) {
    QVector<StrokeItem> items;
    QVector<double> allHeights;
    double maxH = 0.0;
    for (const auto& s : strokes) {
        if (!lineStrokeIds.contains(s.id) || !isInkStroke(s))
            continue;
        const QRectF b = computeBounds(s.points);
        items.append({&s, b});
        if (b.height() > 0.5) {
            allHeights.append(b.height());
            maxH = std::max(maxH, b.height());
        }
    }
    if (items.size() < 2 || allHeights.isEmpty())
        return {};

    // Calcular baseH usando trazos de cuerpo (>= 40% de la altura máxima) para que
    // múltiples marcas pequeñas (p. ej. "3″") no reduzcan la mediana.
    QVector<double> bodyHeights;
    for (double h : allHeights) {
        if (h >= maxH * 0.40)
            bodyHeights.append(h);
    }
    const double baseH = std::clamp(
        bodyHeights.isEmpty() ? medianValue(allHeights) : medianValue(bodyHeights), 1.5, 400.0);

    QVector<StrokeItem> bodies;
    QVector<StrokeItem> candidates;
    QRectF bodiesBounds;
    for (const auto& it : items) {
        const double maxDim = std::max(it.bounds.width(), it.bounds.height());
        if (maxDim <= baseH * 0.50) {
            candidates.append(it);
        } else {
            bodies.append(it);
            bodiesBounds = bodiesBounds.isEmpty() ? it.bounds : bodiesBounds.united(it.bounds);
        }
    }
    if (bodies.isEmpty() || candidates.isEmpty())
        return {};

    struct RawMark {
        QString strokeId;
        QRectF bounds;
        QString symbol;
        double anchorRightX = 0.0;
        double normX = 0.0;
    };
    QVector<RawMark> rawMarks;

    for (const auto& cand : candidates) {
        const QRectF mb = cand.bounds;
        const double w = mb.width();
        const double h = mb.height();
        const double maxDim = std::max(w, h);
        if (maxDim < baseH * 0.12)
            continue;

        // Rechazar cualquier marca situada directamente sobre un cuerpo (tildes áéíóú, ñ, punto de i/j).
        bool aboveBodyCenter = false;
        for (const auto& b : bodies) {
            const QRectF& bb = b.bounds;
            const bool strictlyAbove = mb.bottom() <= bb.top() + bb.height() * 0.25;
            const double padX = strictlyAbove
                ? std::max(baseH * 0.16, bb.width() * 0.22)
                : std::max(baseH * 0.04, bb.width() * 0.05);
            const double maxBottom = strictlyAbove
                ? (bb.top() + bb.height() * 0.25)
                : (bb.top() + bb.height() * 0.35);
            if (mb.center().x() >= bb.left() - padX && mb.center().x() <= bb.right() + padX
                && mb.bottom() <= maxBottom
                && mb.top() >= bb.top() - baseH * 0.85) {
                aboveBodyCenter = true;
                break;
            }
        }
        if (aboveBodyCenter)
            continue;

        // Buscar el cuerpo inmediatamente a la izquierda en banda superior.
        const StrokeItem* bestPrev = nullptr;
        double bestGap = 1e9;
        for (const auto& b : bodies) {
            const QRectF& bb = b.bounds;
            if (mb.center().x() < bb.right() - bb.width() * 0.12)
                continue;
            if (bb.right() > mb.left() + bb.width() * 0.22)
                continue;
            const double gap = mb.left() - bb.right();
            if (gap > baseH * 0.75)
                continue;
            if (mb.bottom() > bb.top() + bb.height() * 0.58
                || mb.top() < bb.top() - baseH * 0.45) {
                continue;
            }
            const double absGap = std::max(0.0, gap);
            if (absGap < bestGap) {
                bestGap = absGap;
                bestPrev = &b;
            }
        }
        if (!bestPrev)
            continue;

        const Stroke& st = *cand.stroke;
        const qsizetype pts = st.points.size();
        const double pathLen = polylineLength(st);
        const double startEnd = pts >= 2
            ? std::hypot(st.points.front().x - st.points.back().x,
                         st.points.front().y - st.points.back().y)
            : 1e9;
        const double aspect = w / std::max(1e-3, h);
        const bool isClosedCircle = (pts >= 6)
                                    && (startEnd <= maxDim * 0.55)
                                    && (pathLen >= 2.2 * maxDim)
                                    && (aspect >= 0.45 && aspect <= 2.2);

        QString symbol;
        if (isClosedCircle) {
            symbol = QStringLiteral("°");
        } else if (h >= w * 0.75 && h >= baseH * 0.12 && h <= baseH * 0.48
                   && pathLen < 2.1 * maxDim) {
            // Evitar confundir tildes inclinadas a la derecha (p. ej. "á" antes de "s" en "estás") con prima.
            bool followedByBody = false;
            for (const auto& b : bodies) {
                const QRectF& bb = b.bounds;
                if (bb.left() > mb.left() - baseH * 0.15
                    && bb.left() - mb.right() <= baseH * 0.55
                    && bb.top() <= mb.bottom() + baseH * 0.45
                    && bb.bottom() >= mb.bottom()) {
                    followedByBody = true;
                    break;
                }
            }
            if (followedByBody)
                continue;
            symbol = QStringLiteral("′");
        } else {
            continue;
        }

        const double anchorRightX = bestPrev->bounds.right();
        const double normX = std::clamp(
            (anchorRightX - bodiesBounds.left()) / std::max(1.0, bodiesBounds.width()), 0.0, 1.0);
        rawMarks.append({st.id, mb, symbol, anchorRightX, normX});
    }

    std::stable_sort(rawMarks.begin(), rawMarks.end(), [](const RawMark& a, const RawMark& b) {
        return a.bounds.left() < b.bounds.left();
    });

    QVector<SuperscriptMark> result;
    result.reserve(rawMarks.size());
    for (qsizetype i = 0; i < rawMarks.size(); ++i) {
        const RawMark& cur = rawMarks[i];
        if (cur.symbol == QStringLiteral("′") && i + 1 < rawMarks.size()
            && rawMarks[i + 1].symbol == QStringLiteral("′")) {
            const RawMark& next = rawMarks[i + 1];
            const double gapX = next.bounds.left() - cur.bounds.right();
            const double dy = std::abs(next.bounds.center().y() - cur.bounds.center().y());
            if (gapX <= baseH * 0.35 && dy <= baseH * 0.25) {
                result.append({cur.strokeId, {next.strokeId}, QStringLiteral("″"),
                               cur.normX, cur.anchorRightX});
                ++i;
                continue;
            }
        }
        result.append({cur.strokeId, {}, cur.symbol, cur.normX, cur.anchorRightX});
    }
    return result;
}


bool TextOcrEngine::looksLikeMathOrIsolatedSymbol(const QString& text) {
    const QString trimmed = text.trimmed();
    if (trimmed.size() <= 1)
        return true;

    static const QString kGreek = QStringLiteral("αβγδεθλμπσφωΔΣΩ");
    for (const QChar ch : trimmed) {
        if (ch == u'=' || kGreek.contains(ch))
            return true;
    }

    static const QRegularExpression kFuncCall(QStringLiteral(R"(^[A-Za-z]{1,3}\([A-Za-z0-9,+\- ]{1,5}\)$)"));
    if (kFuncCall.match(trimmed).hasMatch())
        return true;

    bool hasMathOp = false;
    for (const QChar ch : trimmed) {
        if (ch == u'+' || ch == u'*' || ch == u'/' || ch == u'×' || ch == u'÷' || ch == u'^') {
            hasMathOp = true;
            break;
        }
    }
    if (!hasMathOp) {
        static const QRegularExpression kInlineMinus(QStringLiteral(R"((?:^|[\s(])[0-9A-Za-z]\s*-\s*[0-9A-Za-z](?:$|[\s)]))"));
        if (kInlineMinus.match(trimmed).hasMatch())
            hasMathOp = true;
    }
    if (hasMathOp) {
        static const QRegularExpression kSpanishWord3(QStringLiteral(R"([A-Za-záéíóúüñÁÉÍÓÚÜÑ]{3,})"));
        if (!kSpanishWord3.match(trimmed).hasMatch())
            return true;
    }
    return false;
}


} // namespace finily
