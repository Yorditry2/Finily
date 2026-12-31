#include "MathOcrEngine.h"
#include "MathOcrInternal.h"
#include "core/Utils.h"

#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPen>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace finily {
using namespace math_ocr_detail;

namespace {

QImage rasterizeStrokesImpl(const QVector<Stroke>& strokes,
                            const QSet<QString>& selectedIds,
                            double strokeToGlyphRatio) {
    if (selectedIds.isEmpty())
        return {};

    QVector<const Stroke*> selected;
    selected.reserve(strokes.size());

    double minX = std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();
    bool hasPoint = false;

    QVector<double> sizes;
    QVector<double> glyphHeights;
    QVector<double> strokeSpans;
    for (const Stroke& stroke : strokes) {
        if (!selectedIds.contains(stroke.id) || !isRecognizableInkTool(stroke.tool)
            || stroke.points.isEmpty()) {
            continue;
        }
        double sMinX = std::numeric_limits<double>::infinity();
        double sMinY = std::numeric_limits<double>::infinity();
        double sMaxX = -std::numeric_limits<double>::infinity();
        double sMaxY = -std::numeric_limits<double>::infinity();
        bool strokeHasValidPoint = false;
        for (const StrokePoint& pt : stroke.points) {
            if (!isFinite(pt.x) || !isFinite(pt.y))
                continue;
            minX = std::min(minX, pt.x);
            minY = std::min(minY, pt.y);
            maxX = std::max(maxX, pt.x);
            maxY = std::max(maxY, pt.y);
            sMinX = std::min(sMinX, pt.x);
            sMinY = std::min(sMinY, pt.y);
            sMaxX = std::max(sMaxX, pt.x);
            sMaxY = std::max(sMaxY, pt.y);
            hasPoint = true;
            strokeHasValidPoint = true;
        }
        if (strokeHasValidPoint) {
            selected.append(&stroke);
            if (isFinite(stroke.size) && stroke.size > 0.1)
                sizes.append(std::clamp(stroke.size, 1.2, 12.0));
            const double sW = std::max(0.0, sMaxX - sMinX);
            const double sH = std::max(0.0, sMaxY - sMinY);
            const double sSpan = std::max(sW, sH);
            if (sSpan >= 4.0) {
                strokeSpans.append(sSpan);
                // Excluir barras casi horizontales (signo '-', '=', raya de fracción) del alto típico de glifo
                if (sH >= sW * 0.25 && sH >= 4.0)
                    glyphHeights.append(sH);
            }
        }
    }

    if (!hasPoint || selected.isEmpty())
        return {};

    double refSize = 2.6;
    if (!sizes.isEmpty()) {
        std::sort(sizes.begin(), sizes.end());
        refSize = sizes[sizes.size() / 2];
    }

    const double w = std::max(maxX - minX, 1.0);
    const double h = std::max(maxY - minY, 1.0);

    // Estimar el tamaño característico de los símbolos en coordenadas del mundo (mediana de trazos no-barra)
    double charSymbolWorld = std::min(w, h);
    if (!glyphHeights.isEmpty()) {
        std::sort(glyphHeights.begin(), glyphHeights.end());
        charSymbolWorld = glyphHeights[glyphHeights.size() / 2];
    } else if (!strokeSpans.isEmpty()) {
        std::sort(strokeSpans.begin(), strokeSpans.end());
        charSymbolWorld = strokeSpans[strokeSpans.size() / 2];
    }
    charSymbolWorld = std::max(charSymbolWorld, std::max(10.0, refSize * 4.0));

    // Calibración empírica para pix2text-mfr-1.5 (DeiT 384x384, parches 16x16):
    // - Limitar la altura típica de glifo a ~84 px evita que fórmulas cortas (p.ej. `a^n`) se inflen
    //   y pierdan proporción de trazos o margen blanco.
    // - Mantener relación 1:1 centrada en 384x384 para relaciones de aspecto normales (<= 5.5:1)
    //   evita deformación geométrica y reescalado extra en recognizeImage().
    constexpr double kTargetGlyphPx = 84.0;
    constexpr double kUsableCanvasFrac = 0.84;

    const double usablePx = double(kDefaultImageSize) * kUsableCanvasFrac;
    const double scaleFit = usablePx / std::max(w, h);
    const double scaleGlyph = kTargetGlyphPx / charSymbolWorld;
    const double scale = std::min(scaleFit, scaleGlyph);

    const double contentAspect = w / std::max(1.0, h);
    int rw = kDefaultImageSize;
    int rh = kDefaultImageSize;
    if (contentAspect > 5.5) {
        const double padPx = std::max(16.0, charSymbolWorld * scale * 0.45);
        rh = std::clamp(int(std::lround(h * scale + 2.0 * padPx)), 64, kDefaultImageSize);
    }

    // Grosor de trazo adaptativo proporcional al tamaño de símbolo en píxeles de destino
    const double symbolPx = charSymbolWorld * scale;
    const double strokePx = std::clamp(symbolPx * strokeToGlyphRatio, 2.2, 8.0);

    const double offsetX = (double(rw) - w * scale) * 0.5 - minX * scale;
    const double offsetY = (double(rh) - h * scale) * 0.5 - minY * scale;
    auto mapPt = [&](const StrokePoint& pt) -> QPointF {
        return {pt.x * scale + offsetX, pt.y * scale + offsetY};
    };

    QImage img(rw, rh, QImage::Format_RGB888);
    img.fill(Qt::white);

    QPainter painter(&img);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QPen inkPen(Qt::black, strokePx, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);

    for (const Stroke* stroke : selected) {
        QVector<QPointF> pts;
        pts.reserve(stroke->points.size());
        for (const StrokePoint& p : stroke->points) {
            if (isFinite(p.x) && isFinite(p.y))
                pts.append(mapPt(p));
        }
        if (pts.isEmpty())
            continue;

        if (pts.size() == 1) {
            const double r = std::max(1.6, strokePx * 0.55);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::black);
            painter.drawEllipse(pts.front(), r, r);
            continue;
        }

        painter.setBrush(Qt::NoBrush);
        painter.setPen(inkPen);
        QPainterPath path;
        path.moveTo(pts.front());
        if (pts.size() == 2) {
            path.lineTo(pts[1]);
        } else {
            // Suavizado cuadrático por puntos medios: suave en curvas orgánicas y sin sobrepaso en vértices agudos
            for (qsizetype i = 1; i + 1 < pts.size(); ++i) {
                const QPointF mid = 0.5 * (pts[i] + pts[i + 1]);
                path.quadTo(pts[i], mid);
            }
            path.lineTo(pts.back());
        }
        painter.drawPath(path);
    }

    painter.end();
    return img;
}

} // namespace

QImage MathOcrEngine::rasterizeStrokesForLines(const QVector<Stroke>& strokes,
                                               const QSet<QString>& selectedIds) {
    struct Ink {
        QVector<QPointF> points;
        QRectF box;
    };
    std::vector<Ink> inks;
    double tallest = 0.0;
    for (const Stroke& stroke : strokes) {
        if (!selectedIds.contains(stroke.id) || !isRecognizableInkTool(stroke.tool))
            continue;
        Ink ink;
        for (const StrokePoint& p : stroke.points) {
            if (isFinite(p.x) && isFinite(p.y))
                ink.points.append(QPointF(p.x, p.y));
        }
        if (ink.points.isEmpty())
            continue;
        ink.box = QPolygonF(ink.points).boundingRect();
        tallest = std::max(tallest, ink.box.height());
        inks.push_back(std::move(ink));
    }
    if (inks.empty())
        return {};

    const auto middle = [](QVector<double>& values, double fallback) {
        if (values.isEmpty())
            return fallback;
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    // Altura de letra y proporción ancho/alto, sin contar rayas, signos ni puntos.
    QVector<double> heights;
    QVector<double> proportions;
    for (const Ink& ink : inks) {
        const double w = ink.box.width();
        const double h = ink.box.height();
        if (h <= tallest * 0.3)
            continue;
        heights.append(h);
        if (w > h * 0.35 && w < h * 4.0)
            proportions.append(w / h);
    }
    double widest = 0.0;
    for (const Ink& ink : inks)
        widest = std::max(widest, ink.box.width());
    const double letter = std::max(middle(heights, std::max(tallest, widest)), 1.0);
    // Detectar si hay >= 2 filas separadas verticalmente con solapamiento horizontal (matrices/sistemas):
    // en ese caso no colapsar huecos ni estrechar para no fusionar columnas.
    bool multiRowColumns = false;
    if (inks.size() >= 2) {
        QVector<QRectF> rowBoxes;
        std::vector<Ink> byTop = inks;
        std::sort(byTop.begin(), byTop.end(), [](const Ink& a, const Ink& b) { return a.box.top() < b.box.top(); });
        for (const Ink& ink : byTop) {
            if (rowBoxes.isEmpty() || ink.box.top() > rowBoxes.last().bottom() - letter * 0.15)
                rowBoxes.append(ink.box);
            else
                rowBoxes.last() = rowBoxes.last().united(ink.box);
        }
        if (rowBoxes.size() >= 2) {
            for (qsizetype r1 = 0; r1 < rowBoxes.size() && !multiRowColumns; ++r1) {
                for (qsizetype r2 = r1 + 1; r2 < rowBoxes.size(); ++r2) {
                    const double ox = std::min(rowBoxes[r1].right(), rowBoxes[r2].right())
                                      - std::max(rowBoxes[r1].left(), rowBoxes[r2].left());
                    if (ox > letter * 0.5) {
                        multiRowColumns = true;
                        break;
                    }
                }
            }
        }
    }
    // Una letra muy apaisada deja de parecerse a sí misma (la "c" se vuelve "⊂"): se estrecha.
    const double squeeze = multiRowColumns ? 1.0 : std::min(1.0, 0.8 / middle(proportions, 0.8));

    // El aire de más entre símbolos no significa nada y solo encoge la fórmula.
    std::sort(inks.begin(), inks.end(), [](const Ink& a, const Ink& b) { return a.box.left() < b.box.left(); });
    double removed = 0.0;
    double reached = inks.front().box.left() * squeeze;
    QRectF all;
    for (Ink& ink : inks) {
        if (!multiRowColumns)
            removed += std::max(0.0, ink.box.left() * squeeze - reached - letter * kMaxGapRatio);
        reached = std::max(reached, ink.box.right() * squeeze);
        for (QPointF& p : ink.points)
            p.setX(p.x() * squeeze - removed);
        const QRectF box = QPolygonF(ink.points).boundingRect();
        const QRectF padded = box.adjusted(-letter * 0.2, -letter * 0.2, letter * 0.2, letter * 0.2);
        all = all.isNull() ? padded : all.united(padded);
    }

    // TexTeller se entrenó con la fórmula arriba a la izquierda y sin deformar.
    const double scale = std::min({kLineImageSize / all.width(), kLineImageSize / all.height(), 110.0 / letter});
    const double pen = std::max(letter * scale * 0.055, 1.6);
    QImage image(kLineImageSize, kLineImageSize, QImage::Format_RGB888);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(Qt::black, pen, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    for (Ink& ink : inks) {
        for (QPointF& p : ink.points)
            p = (p - all.topLeft()) * scale;
        if (ink.points.size() == 1)
            painter.drawPoint(ink.points.front());
        else
            painter.drawPolyline(ink.points.constData(), int(ink.points.size()));
    }
    painter.end();
    return image;
}


QImage MathOcrEngine::rasterizeStrokesForOcr(const QVector<Stroke>& strokes,
                                             const QSet<QString>& selectedIds) {
    return rasterizeStrokesImpl(strokes, selectedIds, 0.048);
}

QImage MathOcrEngine::rasterizeStrokesForOcrBold(const QVector<Stroke>& strokes,
                                                 const QSet<QString>& selectedIds) {
    return rasterizeStrokesImpl(strokes, selectedIds, 0.068);
}


QVector<QVector<QSet<QString>>> MathOcrEngine::segmentStrokesForLargeMath(
    const QVector<Stroke>& strokes,
    const QSet<QString>& selectedIds) {
    constexpr double kMaxChunkGlyphs = 20.0;
    const auto computeBounds = [](const QVector<StrokePoint>& pts) {
        double x0 = pts.front().x, x1 = x0, y0 = pts.front().y, y1 = y0;
        for (const StrokePoint& pt : pts) {
            if (!isFinite(pt.x) || !isFinite(pt.y)) continue;
            x0 = std::min(x0, pt.x); x1 = std::max(x1, pt.x);
            y0 = std::min(y0, pt.y); y1 = std::max(y1, pt.y);
        }
        return QRectF(x0, y0, x1 - x0, y1 - y0);
    };
    struct Piece {
        QSet<QString> ids;
        QRectF box;
        double level = 0.0; // altura a la que se apoya en su renglón
        bool bar = false;
        int line = -1;
    };
    QVector<Piece> pieces;
    QVector<double> heights;
    for (const Stroke& s : strokes) {
        if (!selectedIds.contains(s.id) || !isRecognizableInkTool(s.tool) || s.points.isEmpty())
            continue;
        const QRectF b = computeBounds(s.points);
        if (!std::isfinite(b.width()) || !std::isfinite(b.height()))
            continue;
        Piece piece{{s.id}, QRectF(b.topLeft(), QSizeF(std::max(b.width(), 1e-3), std::max(b.height(), 1e-3)))};
        piece.bar = b.height() <= b.width() * 0.3;
        piece.level = piece.box.center().y();
        pieces.append(piece);
        if (!piece.bar)
            heights.append(b.height());
    }
    if (pieces.isEmpty())
        return {};

    // Alto de una letra normal; todos los umbrales dependen de él y no del zoom.
    double glyphH = 0.0;
    if (heights.isEmpty()) {
        for (const Piece& piece : pieces)
            glyphH = std::max(glyphH, piece.box.width());
    } else {
        std::sort(heights.begin(), heights.end());
        const double tallest = heights[heights.size() * 9 / 10];
        heights.removeIf([&](double h) { return h < tallest * 0.4; });
        glyphH = heights[heights.size() / 2];
    }

    for (Piece& piece : pieces)
        piece.bar = piece.bar && piece.box.height() <= glyphH * 0.45; // una raíz ancha no es una raya

    // 1) Una fracción o una raíz es una sola pieza, aunque ocupe la altura de dos renglones.
    const auto absorb = [&](qsizetype into, const QVector<qsizetype>& others) {
        for (const qsizetype k : others) {
            pieces[into].ids.unite(pieces[k].ids);
            pieces[into].box = pieces[into].box.united(pieces[k].box);
        }
        QVector<qsizetype> doomed = others;
        std::sort(doomed.begin(), doomed.end(), std::greater<>());
        for (const qsizetype k : doomed)
            pieces.removeAt(k);
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (qsizetype i = 0; i < pieces.size() && !changed; ++i) {
            const Piece& piece = pieces[i];
            // Una raya larga solo puede ser de fracción: admite numerador y denominador más separados.
            const double reach = glyphH * (piece.box.width() > 1.5 * glyphH ? 1.1 : 0.7);
            QVector<qsizetype> above, below, inside;
            for (qsizetype k = 0; k < pieces.size(); ++k) {
                if (k == i)
                    continue;
                const QRectF& b = pieces[k].box;
                const double cx = b.center().x();
                if (piece.box.adjusted(0, -0.1 * glyphH, 0.1 * glyphH, 0.1 * glyphH).contains(b))
                    inside.append(k);
                if (!piece.bar || pieces[k].bar || cx < piece.box.left() - 0.1 * glyphH
                    || cx > piece.box.right() + 0.1 * glyphH) {
                    continue;
                }
                const double up = piece.box.top() - b.bottom();
                const double down = b.top() - piece.box.bottom();
                if (up > -0.25 * glyphH && up < reach && b.center().y() < piece.level)
                    above.append(k);
                else if (down > -0.25 * glyphH && down < reach && b.center().y() > piece.level)
                    below.append(k);
            }
            const bool fraction = piece.bar && piece.box.width() >= 0.7 * glyphH && !above.isEmpty()
                                  && !below.isEmpty();
            const bool container = !piece.bar && piece.box.width() > 1.2 * glyphH && !inside.isEmpty();
            if (fraction || container) {
                const double level = fraction ? piece.level : piece.box.center().y();
                const QVector<qsizetype> members = fraction ? above + below : inside;
                const qsizetype shift = std::count_if(members.cbegin(), members.cend(),
                                                      [&](qsizetype k) { return k < i; });
                absorb(i, members);
                pieces[i - shift].level = level;
                pieces[i - shift].bar = false;
                changed = true;
            }
        }
    }

    // 2) Renglones: las letras de tamaño normal forman grupos por altura, separados por un salto.
    QVector<qsizetype> bodies;
    for (qsizetype i = 0; i < pieces.size(); ++i) {
        const double h = pieces[i].box.height();
        if (!pieces[i].bar && h >= glyphH * 0.62 && (h < glyphH * 1.9 || pieces[i].ids.size() > 1))
            bodies.append(i);
    }
    std::sort(bodies.begin(), bodies.end(),
              [&](qsizetype a, qsizetype b) { return pieces[a].level < pieces[b].level; });
    int lineCount = bodies.isEmpty() ? 1 : 0;
    double lastLevel = -std::numeric_limits<double>::infinity();
    for (const qsizetype i : std::as_const(bodies)) {
        if (pieces[i].level - lastLevel > glyphH * 0.55)
            ++lineCount;
        pieces[i].line = lineCount - 1;
        lastLevel = pieces[i].level;
    }
    // Una fila de exponentes también da un salto, pero queda cerca de sus bases y es más pequeña.
    const auto middle = [](QVector<double> values) {
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    };
    for (int upper = 0; upper + 1 < lineCount;) {
        std::array<QVector<double>, 2> levels, sizes;
        for (const qsizetype i : std::as_const(bodies)) {
            const int side = pieces[i].line - upper;
            if (side == 0 || side == 1) {
                levels[size_t(side)].append(pieces[i].level);
                sizes[size_t(side)].append(pieces[i].box.height());
            }
        }
        const double above = middle(sizes[0]);
        const double below = middle(sizes[1]);
        const double distance = middle(levels[1]) - middle(levels[0]);
        const double needed = std::max(above, below) * (above < below * 0.85 ? 1.5 : 1.0);
        if (distance >= needed) {
            ++upper;
            continue;
        }
        for (const qsizetype i : std::as_const(bodies)) {
            if (pieces[i].line > upper)
                --pieces[i].line;
        }
        --lineCount;
    }
    // El paréntesis de una matriz o la llave de un sistema abarcan varias filas: son una sola fórmula.
    for (const Piece& piece : std::as_const(pieces)) {
        if (piece.ids.size() > 1 || piece.box.height() < glyphH * 1.9)
            continue;
        int first = lineCount;
        int last = -1;
        for (const qsizetype i : std::as_const(bodies)) {
            if (pieces[i].level > piece.box.top() + 0.25 * glyphH
                && pieces[i].level < piece.box.bottom() - 0.25 * glyphH) {
                first = std::min(first, pieces[i].line);
                last = std::max(last, pieces[i].line);
            }
        }
        if (last <= first)
            continue;
        for (const qsizetype i : std::as_const(bodies)) {
            if (pieces[i].line > last)
                pieces[i].line -= last - first;
            else if (pieces[i].line > first)
                pieces[i].line = first;
        }
        lineCount -= last - first;
    }
    // Un "renglón" de una sola letra es un exponente grande o un trazo suelto, no otra línea.
    QVector<int> members(lineCount, 0);
    for (const qsizetype i : std::as_const(bodies))
        ++members[pieces[i].line];
    for (const qsizetype i : std::as_const(bodies)) {
        if (members[pieces[i].line] < 2)
            pieces[i].line = -1;
    }

    // Exponentes, signos y rayas van con la letra más próxima; lo que queda bajo una letra
    // cuesta más que lo que queda a su lado o arriba, para no robar los exponentes de la línea de abajo.
    QVector<int> assigned(pieces.size(), 0);
    for (qsizetype i = 0; i < pieces.size(); ++i) {
        if (pieces[i].line >= 0) {
            assigned[i] = pieces[i].line;
            continue;
        }
        double best = std::numeric_limits<double>::infinity();
        for (const qsizetype k : std::as_const(bodies)) {
            if (pieces[k].line < 0 || k == i)
                continue;
            const QRectF& a = pieces[i].box;
            const QRectF& b = pieces[k].box;
            const double dx = std::max({0.0, a.left() - b.right(), b.left() - a.right()});
            const double dy = pieces[i].level - pieces[k].level;
            const double cost = 0.5 * dx + (dy > 0 ? 1.5 * dy : -dy);
            if (cost < best) {
                best = cost;
                assigned[i] = pieces[k].line;
            }
        }
    }

    QVector<QVector<qsizetype>> lines(lineCount);
    for (qsizetype i = 0; i < pieces.size(); ++i)
        lines[assigned[i]].append(i);
    lines.removeIf([](const QVector<qsizetype>& line) { return line.isEmpty(); });

    // 3) Un renglón muy largo se parte para que el modelo lo vea a buen tamaño. Se corta en huecos,
    //    y a ser posible justo antes de un "=" o un "-", donde la fórmula admite leerse por partes.
    QVector<QVector<QSet<QString>>> result;
    for (QVector<qsizetype>& line : lines) {
        std::sort(line.begin(), line.end(),
                  [&](qsizetype a, qsizetype b) { return pieces[a].box.left() < pieces[b].box.left(); });
        struct Column {
            QSet<QString> ids;
            double left = 0.0;
            double right = 0.0;
            bool bars = true;
        };
        QVector<Column> columns;
        for (const qsizetype i : std::as_const(line)) {
            const Piece& piece = pieces[i];
            if (columns.isEmpty() || piece.box.left() > columns.last().right + glyphH * 0.05)
                columns.append(Column{{}, piece.box.left(), piece.box.right(), true});
            Column& column = columns.last();
            column.ids.unite(piece.ids);
            column.right = std::max(column.right, piece.box.right());
            column.bars = column.bars && piece.bar;
        }
        double length = 0.0; // ancho del renglón con los huecos ya recortados
        QVector<double> starts;
        for (qsizetype c = 0; c < columns.size(); ++c) {
            if (c > 0)
                length += std::min(columns[c].left - columns[c - 1].right, glyphH * kMaxGapRatio);
            starts.append(length);
            length += columns[c].right - columns[c].left;
        }
        const int chunkCount = std::clamp(int(std::ceil(length / (glyphH * kMaxChunkGlyphs))), 1, 6);
        QVector<QSet<QString>> chunks(1);
        qsizetype from = 0;
        for (int n = 1; n < chunkCount; ++n) {
            const double ideal = length * n / chunkCount;
            qsizetype cut = -1;
            double best = std::numeric_limits<double>::infinity();
            for (qsizetype c = from + 1; c < columns.size(); ++c) {
                const double cost = std::abs(starts[c] - ideal) / glyphH + (columns[c].bars ? 0.0 : 6.0);
                if (cost < best) {
                    best = cost;
                    cut = c;
                }
            }
            if (cut < 0)
                break;
            for (qsizetype c = from; c < cut; ++c)
                chunks.last().unite(columns[c].ids);
            chunks.append(QSet<QString>{});
            from = cut;
        }
        for (qsizetype c = from; c < columns.size(); ++c)
            chunks.last().unite(columns[c].ids);
        result.append(chunks);
    }
    return result;
}


} // namespace finily
