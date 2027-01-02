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

struct Row {
    QVector<StrokeItem> bodies; // de izquierda a derecha
    QVector<StrokeItem> accessories;
};

struct Band {
    double top = 0.0;
    double bottom = 0.0;
    double center() const { return (top + bottom) * 0.5; }
};

Band medianBand(const QVector<StrokeItem>& bodies, qsizetype from = 0) {
    QVector<double> tops, bottoms;
    for (qsizetype i = from; i < bodies.size(); ++i) {
        tops.append(bodies[i].bounds.top());
        bottoms.append(bodies[i].bounds.bottom());
    }
    return {medianValue(tops), medianValue(bottoms)};
}

// Banda del final del renglón. Solo miran los últimos trazos: así un renglón que sube o baja no
// se traga al vecino, cosa que pasaba en las listas apretadas al usar su alto completo.
Band trailingBand(const QVector<StrokeItem>& bodies) {
    return medianBand(bodies, std::max<qsizetype>(0, bodies.size() - 5));
}

// Una letra encaja en el renglón si comparte el centro, el pie («h», «l», «t») o el techo («y», «p»).
bool sameHeight(const Band& band, const QRectF& b, double baseH, double* distOut) {
    const double center = std::abs(b.center().y() - band.center());
    const double edge = std::min(std::abs(b.bottom() - band.bottom), std::abs(b.top() - band.top));
    const double overlap = std::min(band.bottom, b.bottom()) - std::max(band.top, b.top());
    const double minH = std::max(1e-3, std::min(band.bottom - band.top, b.height()));
    *distOut = std::min(center, edge);
    return center <= baseH * 0.95 || edge <= baseH * 0.55 || overlap >= minH * 0.5;
}

bool isSmallMark(const QRectF& b, double baseH) {
    return std::max(b.width(), b.height()) <= baseH * 0.36
           || (b.width() > b.height() * 1.80 && b.height() <= baseH * 0.45);
}

bool isDash(const QRectF& b, double baseH) {
    return b.width() >= baseH * 0.5 && b.height() <= b.width() * 0.3;
}

// Travesaños de «t», comas, rabos de «y» o signos «?» no tienen la altura de una letra y abren un
// renglón propio. Vuelven al renglón cuyas letras vecinas tocan.
void adoptStrayBodies(QVector<Row>& rows, double baseH) {
    for (qsizetype r = 0; r < rows.size(); ++r) {
        QVector<StrokeItem> kept;
        const Band own = medianBand(rows[r].bodies);
        for (const StrokeItem& stray : std::as_const(rows[r].bodies)) {
            const QRectF& b = stray.bounds;
            qsizetype host = -1;
            // Una tilde grande puede volar más que el resto.
            const bool tilde = rows[r].bodies.size() == 1 && std::max(b.width(), b.height()) <= baseH * 0.8;
            double best = baseH * (tilde ? 1.2 : rows[r].bodies.size() <= 2 ? 0.7 : 0.25);
            for (qsizetype h = 0; h < rows.size(); ++h) {
                if (h == r || rows[h].bodies.size() <= rows[r].bodies.size())
                    continue;
                // Con más de tres trazos puede ser un renglón de verdad: solo cede si está a la par.
                const Band other = medianBand(rows[h].bodies);
                if (rows[r].bodies.size() > 3
                    && std::min(std::abs(own.top - other.top), std::abs(own.bottom - other.bottom)) > baseH * 0.6)
                    continue;
                for (const StrokeItem& it : std::as_const(rows[h].bodies)) {
                    const double dx = std::max({0.0, it.bounds.left() - b.right(), b.left() - it.bounds.right()});
                    const double dy = std::max({0.0, it.bounds.top() - b.bottom(), b.top() - it.bounds.bottom()});
                    if (dx <= baseH * 1.5 && dy < best) {
                        best = dy;
                        host = h;
                    }
                }
            }
            if (host >= 0)
                rows[host].bodies.append(stray);
            else
                kept.append(stray);
        }
        rows[r].bodies = kept;
    }
    rows.removeIf([](const Row& row) { return row.bodies.isEmpty(); });
}

// Grupo de trazos seguidos de un renglón, separado de los demás por un hueco grande.
struct Chunk {
    QVector<StrokeItem> items; // de izquierda a derecha
    QRectF bounds;
    double baseline = 0.0;
    Band body;   // de la letra más alta a la que más baja
    Band middle; // la altura típica

    Chunk(QVector<StrokeItem> its, double baseH) : items(std::move(its)) {
        std::stable_sort(items.begin(), items.end(), [](const StrokeItem& a, const StrokeItem& b) {
            return a.bounds.left() < b.bounds.left();
        });
        QVector<double> bottoms;
        QVector<StrokeItem> letters;
        bool first = true;
        for (const StrokeItem& it : items) {
            bounds = bounds.isEmpty() ? it.bounds : bounds.united(it.bounds);
            if (isSmallMark(it.bounds, baseH))
                continue;
            letters.append(it);
            bottoms.append(it.bounds.bottom());
            body.top = first ? it.bounds.top() : std::min(body.top, it.bounds.top());
            body.bottom = first ? it.bounds.bottom() : std::max(body.bottom, it.bounds.bottom());
            first = false;
        }
        if (bottoms.isEmpty()) {
            body = {bounds.top(), bounds.bottom()};
            bottoms.append(bounds.bottom());
        }
        baseline = medianValue(bottoms);
        middle = letters.isEmpty() ? body : medianBand(letters);
    }
};

// Junta los trozos que son un mismo renglón escrito con huecos grandes o con una palabra algo más
// arriba. Siguen separados los de otro renglón, las columnas, las viñetas y las letras sueltas.
void joinChunksOfSameLine(QVector<Chunk>& chunks, double baseH) {
    const double columnGap = baseH * 3.6;
    const double maxGap = baseH * 8.0;
    const auto sameLine = [&](const Chunk& a, const Chunk& b) {
        const double overlap = std::min(a.body.bottom, b.body.bottom) - std::max(a.body.top, b.body.top);
        const double minH = std::max(1e-3, std::min(a.body.bottom - a.body.top, b.body.bottom - b.body.top));
        return std::abs(a.baseline - b.baseline) <= baseH * 0.8
               || (overlap >= minH * 0.5 && std::abs(a.baseline - b.baseline) <= baseH * 1.5);
    };
    const auto wordLike = [&](const Chunk& c) {
        return c.bounds.width() >= baseH * (c.items.size() > 1 ? 1.1 : 1.6)
               && !(c.items.size() == 1 && isDash(c.bounds, baseH));
    };
    // Otro renglón cercano con el mismo hueco y cuya segunda parte empieza en la misma x.
    const auto inColumns = [&](qsizetype a, qsizetype b) {
        for (qsizetype d = 0; d < chunks.size(); ++d) {
            if (d == a || d == b || std::abs(chunks[d].bounds.left() - chunks[b].bounds.left()) > baseH * 1.5
                || std::abs(chunks[d].baseline - chunks[b].baseline) > baseH * 7.0
                || sameLine(chunks[d], chunks[b]))
                continue;
            for (qsizetype c = 0; c < chunks.size(); ++c) {
                const double gap = chunks[d].bounds.left() - chunks[c].bounds.right();
                if (c != d && c != a && c != b && gap > columnGap && gap < maxGap * 2.0
                    && sameLine(chunks[c], chunks[d]))
                    return true;
            }
        }
        return false;
    };

    // Dos trozos que se pisan a lo ancho y a la misma altura son un renglón que quedó en dos.
    for (qsizetype a = 0; a < chunks.size(); ++a) {
        for (qsizetype b = chunks.size() - 1; b > a; --b) {
            const Chunk& p = chunks[a];
            const Chunk& q = chunks[b];
            const double shared = std::min(p.middle.bottom, q.middle.bottom) - std::max(p.middle.top, q.middle.top);
            const double minH = std::min(p.middle.bottom - p.middle.top, q.middle.bottom - q.middle.top);
            if (std::min(p.bounds.right(), q.bounds.right()) <= std::max(p.bounds.left(), q.bounds.left())
                || shared < minH * 0.5 || minH < baseH * 0.3)
                continue;
            chunks[a] = Chunk(p.items + q.items, baseH);
            chunks.removeAt(b);
        }
    }

    for (bool joined = true; joined;) {
        joined = false;
        for (qsizetype a = 0; a < chunks.size() && !joined; ++a) {
            qsizetype next = -1;
            for (qsizetype b = 0; b < chunks.size(); ++b) {
                if (b == a || chunks[b].bounds.left() < chunks[a].bounds.right() - baseH * 0.3
                    || !sameLine(chunks[a], chunks[b]))
                    continue;
                if (next < 0 || chunks[b].bounds.left() < chunks[next].bounds.left())
                    next = b;
            }
            if (next < 0)
                continue;
            const double gap = chunks[next].bounds.left() - chunks[a].bounds.right();
            if (gap > maxGap)
                continue;
            if (gap > columnGap
                && (!wordLike(chunks[a]) || !wordLike(chunks[next])
                    || isDash(chunks[next].items.front().bounds, baseH) || inColumns(a, next)))
                continue;
            chunks[a] = Chunk(chunks[a].items + chunks[next].items, baseH);
            chunks.removeAt(next);
            joined = true;
        }
    }
}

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
        if (isSmallMark(it.bounds, baseH))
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
        return a.bounds.left() < b.bounds.left();
    });

    QVector<Row> rows;
    for (const auto& it : bodies) {
        qsizetype bestRow = -1;
        double bestDist = 1e18;
        for (qsizetype i = 0; i < rows.size(); ++i) {
            double dist = 0.0;
            if (sameHeight(trailingBand(rows[i].bodies), it.bounds, baseH, &dist) && dist < bestDist) {
                bestDist = dist;
                bestRow = i;
            }
        }
        if (bestRow < 0) {
            rows.append(Row{});
            bestRow = rows.size() - 1;
        }
        rows[bestRow].bodies.append(it);
    }

    adoptStrayBodies(rows, baseH);

    // Fase 2: cada tilde, punto, virgulilla o raya va con la letra que tiene más cerca.
    for (const auto& acc : accessories) {
        const double cy = acc.bounds.center().y();
        qsizetype bestRow = 0;
        double bestScore = 1e18;
        for (qsizetype i = 0; i < rows.size(); ++i) {
            for (const auto& body : rows[i].bodies) {
                const QRectF& b = body.bounds;
                const double dx = std::max({0.0, b.left() - acc.bounds.right(), acc.bounds.left() - b.right()});
                const double dy = cy < b.top() ? (b.top() - cy) * 0.85
                                : cy > b.bottom() ? (cy - b.bottom()) * 1.25
                                                  : std::abs(cy - b.center().y()) * 0.2;
                const double score = dy + dx * 0.45;
                if (score < bestScore) {
                    bestScore = score;
                    bestRow = i;
                }
            }
        }
        rows[bestRow].accessories.append(acc);
    }

    QVector<Chunk> chunks;
    const double colSplitGap = baseH * 3.6;
    for (const auto& r : rows) {
        QVector<StrokeItem> rowAll = r.bodies + r.accessories;
        std::stable_sort(rowAll.begin(), rowAll.end(), [](const StrokeItem& a, const StrokeItem& b) {
            return a.bounds.left() < b.bounds.left();
        });

        QVector<QVector<StrokeItem>> parts;
        double runRight = -1e18;
        for (const auto& it : rowAll) {
            // El guion que abre una lista suele quedar lejos de su texto, pero no es otra columna.
            const bool afterDash = parts.size() == 1 && parts.front().size() == 1
                                   && isDash(parts.front().front().bounds, baseH);
            const double maxGap = afterDash ? colSplitGap * 1.8 : colSplitGap;
            if (parts.isEmpty() || it.bounds.left() - runRight > maxGap) {
                parts.append({it});
                runRight = it.bounds.right();
            } else {
                parts.back().append(it);
                runRight = std::max(runRight, it.bounds.right());
            }
        }
        for (auto& part : parts)
            chunks.append(Chunk(std::move(part), baseH));
    }
    joinChunksOfSameLine(chunks, baseH);

    QVector<OcrLineSegment> segments;
    {
        for (const auto& chunk : chunks) {
            OcrLineSegment seg;
            QVector<double> bodyBottoms;
            QVector<double> bodyHeights;
            double minBodyTop = 1e9;
            double maxBodyBottom = -1e9;
            for (const auto& it : chunk.items) {
                seg.strokeIds.insert(it.stroke->id);
                seg.bounds = seg.bounds.isEmpty() ? it.bounds : seg.bounds.united(it.bounds);
                if (!isSmallMark(it.bounds, baseH) && it.bounds.height() > 0.5) {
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

QVector<Stroke> TextOcrEngine::tidyLineStrokes(const QVector<Stroke>& strokes,
                                               const QSet<QString>& lineStrokeIds) {
    QVector<Stroke> line;
    QVector<double> heights;
    for (const Stroke& s : strokes) {
        if (!lineStrokeIds.contains(s.id) || !isInkStroke(s))
            continue;
        line.append(s);
        line.back().bounds = computeBounds(s.points);
        heights.append(line.back().bounds.height());
    }
    if (line.size() < 2)
        return line;
    std::stable_sort(line.begin(), line.end(), [](const Stroke& a, const Stroke& b) {
        return a.bounds.left() < b.bounds.left();
    });
    const double baseH = std::max(1e-3, medianValue(heights));

    struct Word {
        qsizetype first = 0;
        qsizetype last = 0;
        double left = 0.0;
        double right = 0.0;
        double bottom = 0.0;
        double center = 0.0;
    };
    QVector<Word> words;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QRectF& b = line[i].bounds;
        if (words.isEmpty() || b.left() - words.back().right > baseH * 1.1)
            words.append({i, i, b.left(), b.right()});
        words.back().last = i;
        words.back().right = std::max(words.back().right, b.right());
    }
    QVector<double> bottoms, centers;
    for (Word& word : words) {
        QVector<double> bs, cs;
        for (qsizetype i = word.first; i <= word.last; ++i) {
            if (isSmallMark(line[i].bounds, baseH))
                continue;
            bs.append(line[i].bounds.bottom());
            cs.append(line[i].bounds.center().y());
        }
        if (bs.isEmpty()) { // una coma o un punto sueltos siguen a la palabra anterior
            word.bottom = word.center = std::numeric_limits<double>::quiet_NaN();
            continue;
        }
        word.bottom = medianValue(bs);
        word.center = medianValue(cs);
        bottoms.append(word.bottom);
        centers.append(word.center);
    }
    const double lineBottom = medianValue(bottoms);
    const double lineCenter = medianValue(centers);

    double shiftX = 0.0;
    double shiftY = 0.0;
    for (qsizetype w = 0; w < words.size(); ++w) {
        const Word& word = words[w];
        if (w > 0)
            shiftX -= std::max(0.0, word.left - words[w - 1].right - baseH * 2.5);
        if (!std::isnan(word.bottom)) {
            // Solo cuenta como palabra movida si pie y centro coinciden; una «y» o una «q» no lo es.
            const double db = lineBottom - word.bottom;
            const double dc = lineCenter - word.center;
            shiftY = (db * dc > 0.0 && std::min(std::abs(db), std::abs(dc)) > baseH * 0.45)
                ? std::copysign(std::min(std::abs(db), std::abs(dc)), db)
                : 0.0;
        }
        if (shiftX == 0.0 && shiftY == 0.0)
            continue;
        for (qsizetype i = word.first; i <= word.last; ++i) {
            for (StrokePoint& p : line[i].points) {
                p.x += shiftX;
                p.y += shiftY;
            }
            line[i].bounds.translate(shiftX, shiftY);
        }
    }
    return line;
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

    // Una letra griega mal leída dentro de una frase no la convierte en fórmula.
    static const QRegularExpression kSpanishWord4(QStringLiteral(R"([A-Za-záéíóúüñÁÉÍÓÚÜÑ]{4,})"));
    static const QString kGreek = QStringLiteral("αβγδεθλμπσφωΔΣΩ");
    const bool hasWord = kSpanishWord4.match(trimmed).hasMatch();
    for (const QChar ch : trimmed) {
        if (ch == u'=' || (kGreek.contains(ch) && !hasWord))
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
