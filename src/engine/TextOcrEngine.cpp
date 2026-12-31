#include "engine/TextOcrEngine.h"

#include "core/FontCatalog.h"
#include "core/Utils.h"
#include "engine/HandwritingRefiner.h"
#include "engine/InkEngine.h"
#include "engine/OnnxRuntimeLoader.h"
#include "engine/SmartCalc.h"
#include "engine/SpanishLineFusion.h"
#include "engine/SpanishTextCorrector.h"
#include "engine/TextEngine.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <optional>
#include <vector>

namespace finily {
namespace {

constexpr double kMinAutoConfidence = 0.50;
constexpr double kMinManualConfidence = 0.25;
constexpr qint64 kMinModelBytes = 1024 * 1024;
constexpr qint64 kMinDictBytes = 100;

bool isInkStroke(const Stroke& s) {
    return !s.points.isEmpty() && s.tool != ToolType::Highlighter && s.tool != ToolType::Laser;
}

double medianValue(QVector<double> values) {
    if (values.isEmpty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const qsizetype mid = values.size() / 2;
    return (values.size() % 2) ? values[mid] : (values[mid - 1] + values[mid]) * 0.5;
}

struct StrokeItem {
    const Stroke* stroke = nullptr;
    QRectF bounds;
};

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

bool isIsolatedPunctuation(const QString& text) {
    if (text.size() != 1)
        return false;
    const QChar c = text.front();
    return c == u'.' || c == u',' || c == u'-' || c == u'\'' || c == u'|' || c == u'/' || c == u'_';
}

void cleanOcrTextWithHyps(const QString& raw,
                          const QVector<OcrCharHypothesis>& rawHyps,
                          QString& outText,
                          QVector<OcrCharHypothesis>& outHyps) {
    const bool alignHyps = (!rawHyps.isEmpty() && rawHyps.size() == raw.size());
    QString collapsed;
    collapsed.reserve(raw.size());
    QVector<OcrCharHypothesis> collapsedHyps;
    if (alignHyps)
        collapsedHyps.reserve(rawHyps.size());

    bool prevSpace = false;
    for (qsizetype i = 0; i < raw.size(); ++i) {
        const QChar ch = raw[i];
        const bool isTabOrSpace = (ch == u' ' || ch == u'\t');
        if (isTabOrSpace) {
            if (prevSpace)
                continue;
            prevSpace = true;
            collapsed.append(u' ');
        } else {
            prevSpace = false;
            collapsed.append(ch);
        }
        if (alignHyps)
            collapsedHyps.append(rawHyps[i]);
    }

    qsizetype start = 0;
    while (start < collapsed.size() && collapsed[start].isSpace())
        ++start;
    qsizetype end = collapsed.size();
    while (end > start && collapsed[end - 1].isSpace())
        --end;

    outText = collapsed.mid(start, end - start);
    if (alignHyps)
        outHyps = collapsedHyps.mid(start, end - start);
    else
        outHyps.clear();
}

double polylineLength(const Stroke& s) {
    double total = 0.0;
    for (qsizetype i = 1; i < s.points.size(); ++i) {
        total += std::hypot(s.points[i].x - s.points[i - 1].x,
                            s.points[i].y - s.points[i - 1].y);
    }
    return total;
}

// Posición del texto que corresponde a una marca volada, según su x en el renglón.
qsizetype markPosition(const QString& lineText, const SuperscriptMark& mark) {
    auto isBreakChar = [](QChar c) {
        return c.isSpace() || c == u'+' || c == u'-' || c == u'*' || c == u'/' || c == u'='
               || c == u'×' || c == u'÷' || c == u',' || c == u'.' || c == u';' || c == u':'
               || c == u'?' || c == u'!' || c == u')' || c == u']';
    };

    qsizetype insertPos = lineText.size();
    if (mark.normX >= 0.92) {
        while (insertPos > 0 && isBreakChar(lineText[insertPos - 1]))
            --insertPos;
    } else {
        qsizetype idx = std::clamp<qsizetype>(
            qsizetype(std::lround(mark.normX * double(lineText.size()))), 0, lineText.size());
        while (idx < lineText.size() && !isBreakChar(lineText[idx]))
            ++idx;
        while (idx > 0 && lineText[idx - 1].isSpace())
            --idx;
        insertPos = idx;
    }
    return insertPos;
}

bool marksFitText(const QString& text, const QVector<SuperscriptMark>& marks) {
    return std::all_of(marks.cbegin(), marks.cend(), [&](const SuperscriptMark& mark) {
        const qsizetype pos = markPosition(text, mark);
        if (pos <= 0)
            return false;
        const QChar previous = text[pos - 1];
        const bool looseLetter = previous.isLetter() && (pos < 2 || !text[pos - 2].isLetter());
        return previous.isDigit() || looseLetter;
    });
}

QString injectSuperscriptMarks(const QString& lineText, const QVector<SuperscriptMark>& marks) {
    if (marks.isEmpty() || lineText.isEmpty())
        return lineText;

    struct Insertion {
        qsizetype pos = 0;
        QString symbol;
    };
    QVector<Insertion> insertions;
    insertions.reserve(marks.size());

    for (const auto& mark : marks) {
        const qsizetype insertPos = markPosition(lineText, mark);
        // Evitar duplicar si el OCR ya incluyó la misma marca en ese punto.
        const bool dupBefore = (insertPos > 0 && lineText.mid(insertPos - 1, 1) == mark.symbol);
        const bool dupAfter = (insertPos < lineText.size() && lineText.mid(insertPos, 1) == mark.symbol);
        if (!dupBefore && !dupAfter)
            insertions.append({insertPos, mark.symbol});
    }

    std::stable_sort(insertions.begin(), insertions.end(), [](const Insertion& a, const Insertion& b) {
        return a.pos > b.pos;
    });

    QString out = lineText;
    qsizetype lastInsertedPos = -1;
    QString lastSymbol;
    for (const auto& ins : insertions) {
        if (ins.pos == lastInsertedPos && ins.symbol == lastSymbol)
            continue;
        out.insert(ins.pos, ins.symbol);
        lastInsertedPos = ins.pos;
        lastSymbol = ins.symbol;
    }
    return out;
}

QColor dominantInkColor(const QVector<Stroke>& strokes, const QSet<QString>& ids) {
    QHash<QRgb, int> counts;
    QHash<QRgb, QColor> sample;
    for (const auto& s : strokes) {
        if (!ids.contains(s.id) || !isInkStroke(s))
            continue;
        const QRgb rgb = s.color.rgb();
        counts[rgb] += 1;
        sample.insert(rgb, s.color);
    }
    QRgb bestRgb = 0;
    int bestCount = 0;
    for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
        if (it.value() > bestCount) {
            bestCount = it.value();
            bestRgb = it.key();
        }
    }
    return bestCount > 0 ? sample.value(bestRgb) : QColor(QStringLiteral("#0f172a"));
}

double estimateLineSlope(const QVector<StrokeItem>& items, double baseH) {
    QVector<QPointF> pts;
    double minX = 1e9, maxX = -1e9;
    double minY = 1e9, maxY = -1e9;
    const double minH = std::max(0.5, baseH * 0.25);
    for (const auto& it : items) {
        if (it.bounds.height() < minH)
            continue;
        const QPointF p(it.bounds.center().x(), it.bounds.bottom());
        pts.append(p);
        minX = std::min(minX, it.bounds.left());
        maxX = std::max(maxX, it.bounds.right());
        minY = std::min(minY, it.bounds.top());
        maxY = std::max(maxY, it.bounds.bottom());
    }
    const double spanW = maxX - minX;
    const double spanH = std::max(1e-3, maxY - minY);
    if (pts.size() < 3 || spanW <= spanH * 2.5)
        return 0.0;
    double sumX = 0.0, sumY = 0.0;
    for (const QPointF& p : pts) {
        sumX += p.x();
        sumY += p.y();
    }
    const double mx = sumX / double(pts.size());
    const double my = sumY / double(pts.size());
    double num = 0.0, den = 0.0;
    for (const QPointF& p : pts) {
        num += (p.x() - mx) * (p.y() - my);
        den += (p.x() - mx) * (p.x() - mx);
    }
    if (den < 1e-6)
        return 0.0;
    const double slope = num / den;
    // Solo corregir si está claramente inclinado (> ~2°) y no es una diagonal extrema (< 0.28).
    if (std::abs(slope) <= 0.035 || std::abs(slope) >= 0.28)
        return 0.0;
    return slope;
}

double estimateMedianStemSlope(const QVector<QVector<QPointF>>& polylines, double baseH) {
    QVector<double> slopes;
    const double minStemH = std::max(1.0, baseH * 0.68);
    for (const auto& poly : polylines) {
        if (poly.size() < 4)
            continue;
        double minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
        for (const QPointF& p : poly) {
            minX = std::min(minX, p.x());
            maxX = std::max(maxX, p.x());
            minY = std::min(minY, p.y());
            maxY = std::max(maxY, p.y());
        }
        const double w = maxX - minX;
        const double h = maxY - minY;
        if (h < minStemH || w > h * 0.65)
            continue;
        double sumX = 0.0, sumY = 0.0;
        for (const QPointF& p : poly) {
            sumX += p.x();
            sumY += p.y();
        }
        const double mx = sumX / double(poly.size());
        const double my = sumY / double(poly.size());
        double num = 0.0, den = 0.0;
        for (const QPointF& p : poly) {
            num += (p.y() - my) * (p.x() - mx);
            den += (p.y() - my) * (p.y() - my);
        }
        if (den > 1e-4) {
            const double sl = num / den;
            if (std::abs(sl) > 0.05 && std::abs(sl) < 0.38)
                slopes.append(sl);
        }
    }
    return slopes.isEmpty() ? 0.0 : medianValue(slopes);
}

double snapBaselineToPaper(double baselineY, double step) {
    if (!(step > 0.0))
        return baselineY;
    const double nearest = std::round(baselineY / step) * step;
    const double diff = nearest - baselineY;
    if (std::abs(diff) <= step * 0.38)
        return baselineY + diff * 0.88;
    return baselineY;
}

QVector<QString> loadDictLines(const QString& dictPath, QString* errorOut) {
    QFile f(dictPath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("No se pudo abrir diccionario OCR: %1").arg(dictPath);
        return {};
    }
    const QByteArray bytes = f.readAll();
    const QList<QByteArray> rawLines = bytes.split('\n');
    QVector<QString> vocab;
    vocab.reserve(rawLines.size() + 2);
    // Índice 0: blank CTC.
    vocab.append(QString());
    for (qsizetype i = 0; i < rawLines.size(); ++i) {
        QByteArray line = rawLines[i];
        if (!line.isEmpty() && line.endsWith('\r'))
            line.chop(1);
        // Preservar espacios literales; solo omitir el segmento vacío posterior al último '\n'.
        if (line.isEmpty() && i == rawLines.size() - 1)
            continue;
        QString tok = QString::fromUtf8(line);
        if (tok.size() == 1) {
            switch (tok.front().unicode()) {
            case u'à': case u'â': tok = QStringLiteral("á"); break;
            case u'è': case u'ê': tok = QStringLiteral("é"); break;
            case u'ì': case u'î': tok = QStringLiteral("í"); break;
            case u'ò': case u'ô': tok = QStringLiteral("ó"); break;
            case u'ù': case u'û': tok = QStringLiteral("ú"); break;
            case u'À': case u'Â': tok = QStringLiteral("Á"); break;
            case u'È': case u'Ê': tok = QStringLiteral("É"); break;
            case u'Ì': case u'Î': tok = QStringLiteral("Í"); break;
            case u'Ò': case u'Ô': tok = QStringLiteral("Ó"); break;
            case u'Ù': case u'Û': tok = QStringLiteral("Ú"); break;
            case u'ń': case u'ň': tok = QStringLiteral("ñ"); break;
            case u'Ń': case u'Ň': tok = QStringLiteral("Ñ"); break;
            case u'ı': tok = QStringLiteral("i"); break;
            case u'ç': tok = QStringLiteral("c"); break;
            case u'Ç': tok = QStringLiteral("C"); break;
            case u'ł': tok = QStringLiteral("l"); break;
            case u'Ł': tok = QStringLiteral("L"); break;
            default: break;
            }
        }
        vocab.append(tok);
    }
    // Última clase en latin_PP-OCRv5_mobile_rec (índice 503 de 504): espacio.
    vocab.append(QStringLiteral(" "));
    return vocab;
}

QString stripDiacriticsAndInvertedPunct(const QString& text) {
    QString out;
    out.reserve(text.size());
    for (const QChar ch : text) {
        switch (ch.unicode()) {
        case u'¿':
        case u'¡': continue;
        case u'á': out.append(u'a'); break;
        case u'é': out.append(u'e'); break;
        case u'í': out.append(u'i'); break;
        case u'ó': out.append(u'o'); break;
        case u'ú':
        case u'ü': out.append(u'u'); break;
        case u'ñ': out.append(u'n'); break;
        case u'Á': out.append(u'A'); break;
        case u'É': out.append(u'E'); break;
        case u'Í': out.append(u'I'); break;
        case u'Ó': out.append(u'O'); break;
        case u'Ú':
        case u'Ü': out.append(u'U'); break;
        case u'Ñ': out.append(u'N'); break;
        default: out.append(ch); break;
        }
    }
    return out;
}

bool isXHeightLetter(QChar ch) {
    switch (ch.unicode()) {
    case u'a': case u'c': case u'e': case u'm': case u'n':
    case u'o': case u'r': case u's': case u'u': case u'v':
    case u'w': case u'x': case u'z':
        return true;
    default:
        return false;
    }
}

double weightedMedian(QVector<std::pair<double, double>> samples) {
    if (samples.isEmpty())
        return 0.0;
    std::sort(samples.begin(), samples.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });
    double totalWeight = 0.0;
    for (const auto& s : samples)
        totalWeight += std::max(0.0, s.second);
    if (totalWeight <= 0.0)
        return samples[samples.size() / 2].first;
    double accum = 0.0;
    const double half = totalWeight * 0.5;
    for (const auto& s : samples) {
        accum += std::max(0.0, s.second);
        if (accum >= half)
            return s.first;
    }
    return samples.back().first;
}

TextItem buildParagraphTextItem(const OcrParagraphCluster& cluster,
                                const QVector<OcrLineSegment>& acceptedLines,
                                const QStringList& lineTexts,
                                const QColor& color,
                                const HandwritingBeautifyConfig& config,
                                double paperStepWorld,
                                double worldPerScreenPx,
                                double* outFirstBaseline = nullptr,
                                double* outRefBaselineY = nullptr) {
    TextItem item;
    item.id = freshId();
    item.text = lineTexts.join(QLatin1Char('\n'));
    item.color = color;
    item.fontFamilyIndex = std::clamp(config.fontIndex, 0, int(bundledFonts().size()) - 1);
    item.isLatex = false;

    const double minFont = std::max(0.6, 2.0 * std::max(0.05, worldPerScreenPx));

    if (config.followWriting) {
        constexpr double kRefPx = 64.0;
        QFont refFont = makeCatalogFont(item.fontFamilyIndex, kRefPx);
        refFont.setHintingPreference(QFont::PreferNoHinting);
        const QFontMetricsF refFm(refFont);

        QPainterPath xPath;
        xPath.addText(QPointF(0.0, refFm.ascent()), refFont, QStringLiteral("aoce"));
        const QRectF xRect = xPath.boundingRect();
        const double refXHeight = std::max(8.0, xRect.height());
        const double refBaselineY = xRect.isEmpty() ? refFm.ascent() : xRect.bottom();

        QVector<std::pair<double, double>> estSizes;
        const qsizetype count = std::min(acceptedLines.size(), lineTexts.size());
        for (qsizetype i = 0; i < count; ++i) {
            const auto& line = acceptedLines[i];
            const QString baseLine = stripDiacriticsAndInvertedPunct(lineTexts[i]);
            int xLetterCount = 0;
            double charWeight = 0.0;
            for (const QChar ch : baseLine) {
                if (!ch.isSpace())
                    charWeight += 1.0;
                if (isXHeightLetter(ch))
                    ++xLetterCount;
            }
            charWeight = std::max(1.0, charWeight);

            QPainterPath linePath;
            linePath.addText(QPointF(0.0, refFm.ascent()), refFont,
                             baseLine.isEmpty() ? lineTexts[i] : baseLine);
            const double refLineInkH = linePath.boundingRect().height();

            const double xH = line.xHeight > 0.4 ? line.xHeight : line.medianBodyHeight;
            const double xEst = (xH > 0.4)
                ? kRefPx * (xH / refXHeight)
                : 0.0;
            const double spanEst = (refLineInkH >= refXHeight * 0.7 && line.bodyVisualSpan > 0.5)
                ? kRefPx * (line.bodyVisualSpan / refLineInkH)
                : xEst;
            if (xLetterCount >= 2 && xEst > 0.0) {
                const double clampedSpan = spanEst > 0.0
                    ? std::clamp(spanEst, xEst * 0.82, xEst * 1.22)
                    : xEst;
                estSizes.append({0.62 * xEst + 0.38 * clampedSpan, charWeight});
            } else if (spanEst > 0.0) {
                estSizes.append({spanEst, charWeight});
            } else if (xEst > 0.0) {
                estSizes.append({xEst, charWeight});
            }
        }
        const double fallbackSize =
            kRefPx * (std::max(1.0, cluster.bounds.height() * 0.72) / refXHeight);
        item.fontSize = std::clamp(estSizes.isEmpty() ? fallbackSize : weightedMedian(estSizes),
                                   minFont, 200.0);

        if (acceptedLines.size() >= 2) {
            QVector<double> gaps;
            const double minGap = std::max(0.5, item.fontSize * 0.2);
            for (qsizetype i = 1; i < acceptedLines.size(); ++i) {
                const double dy = acceptedLines[i].baselineY - acceptedLines[i - 1].baselineY;
                if (dy > minGap)
                    gaps.append(dy);
            }
            if (!gaps.isEmpty()) {
                const double deltaY = medianValue(gaps);
                item.lineHeight = std::clamp(deltaY / item.fontSize, 0.95, 2.2);
            }
        }

        double firstBaseline = acceptedLines.isEmpty() ? cluster.bounds.bottom() : acceptedLines.first().baselineY;
        if (config.snapToPaperLines && paperStepWorld > 0.0)
            firstBaseline = snapBaselineToPaper(firstBaseline, paperStepWorld);
        if (outFirstBaseline)
            *outFirstBaseline = firstBaseline;
        if (outRefBaselineY)
            *outRefBaselineY = refBaselineY;
        item.pos = QPointF(cluster.bounds.left(), firstBaseline - refBaselineY * (item.fontSize / kRefPx));
    } else {
        item.fontSize = std::clamp(config.uniformFontSize, 12.0, 72.0);
        item.lineHeight = std::clamp(config.uniformLineHeight, 0.95, 2.0);
        double topY = cluster.bounds.top();
        constexpr double kRefPx = 64.0;
        QFont refFont = makeCatalogFont(item.fontFamilyIndex, kRefPx);
        refFont.setHintingPreference(QFont::PreferNoHinting);
        const double ascent = QFontMetricsF(refFont).ascent() * (item.fontSize / kRefPx);
        if (config.snapToPaperLines && paperStepWorld > 0.0) {
            const double snappedBase = snapBaselineToPaper(topY + ascent, paperStepWorld);
            topY = snappedBase - ascent;
        }
        if (outFirstBaseline)
            *outFirstBaseline = topY + ascent;
        if (outRefBaselineY)
            *outRefBaselineY = QFontMetricsF(refFont).ascent();
        item.pos = QPointF(cluster.bounds.left(), topY);
    }

    item.bounds = computeTextWorldBounds(item);
    return item;
}

// Renglón ya horizontal y con la inclinación suavizada, listo para dibujarse de varias maneras.
struct PreparedLine {
    QVector<QVector<QPointF>> polylines;
    double refY = 0.0;
};

// Maneras de dibujar el renglón para el modelo. Una letra manuscrita que falla con un grosor o
// una proporción suele leerse bien con otra, y las lecturas se combinan después.
struct RasterStyle {
    double padY;    // margen vertical, sobre 48 px
    double stretch; // ensanchado horizontal
    double pen;     // grosor, sobre 48 px
    double shear;   // inclinación añadida
};
constexpr std::array<RasterStyle, 4> kRasterStyles = {{
    {2.0, 1.0, 1.6, -0.12},
    {6.0, 1.4, 1.6, 0.0},
    {4.0, 1.2, 2.2, -0.12},
    {4.0, 1.0, 2.2, 0.0},
}};

PreparedLine prepareLine(const QVector<Stroke>& strokes, const QSet<QString>& lineStrokeIds) {
    QVector<StrokeItem> items;
    QVector<double> heights;
    QRectF allBounds;
    for (const auto& s : strokes) {
        if (!lineStrokeIds.contains(s.id) || !isInkStroke(s))
            continue;
        const QRectF b = computeBounds(s.points);
        items.append({&s, b});
        if (b.height() > 0.5)
            heights.append(b.height());
        allBounds = allBounds.isEmpty() ? b : allBounds.united(b);
    }
    if (items.isEmpty() || allBounds.isEmpty())
        return {};

    const double baseH = std::clamp(heights.isEmpty() ? allBounds.height() : medianValue(heights), 1.5, 400.0);
    const double slope = estimateLineSlope(items, baseH);
    const double angle = -std::atan(slope);
    const double cosA = std::cos(angle);
    const double sinA = std::sin(angle);
    const QPointF pivot = allBounds.center();

    auto rotatePt = [&](const StrokePoint& p) -> QPointF {
        if (slope == 0.0)
            return QPointF(p.x, p.y);
        const double dx = p.x - pivot.x();
        const double dy = p.y - pivot.y();
        return QPointF(pivot.x() + dx * cosA - dy * sinA,
                       pivot.y() + dx * sinA + dy * cosA);
    };

    QVector<QVector<QPointF>> polylines;
    polylines.reserve(items.size());
    for (const auto& it : items) {
        QVector<QPointF> pts;
        pts.reserve(it.stroke->points.size());
        for (const auto& sp : it.stroke->points) {
            if (!isFinite(sp.x) || !isFinite(sp.y))
                continue;
            pts.append(rotatePt(sp));
        }
        if (!pts.isEmpty())
            polylines.append(std::move(pts));
    }
    if (polylines.isEmpty())
        return {};

    // Enderezado suave (45%) de inclinación vertical en trazos altos.
    const double slant = estimateMedianStemSlope(polylines, baseH);
    if (slant != 0.0) {
        const double corr = slant * 0.45;
        const double refY = pivot.y();
        for (auto& poly : polylines) {
            for (QPointF& p : poly)
                p.setX(p.x() - (p.y() - refY) * corr);
        }
    }

    return {polylines, pivot.y()};
}

// `xOrigin` y `xPerPixel` dan la recta que lleva cada píxel del resultado a la x de la tinta.
QImage renderLine(const PreparedLine& line, const RasterStyle& style, double* xOrigin = nullptr,
                  double* xPerPixel = nullptr) {
    QVector<QVector<QPointF>> polylines = line.polylines;
    for (auto& poly : polylines) {
        for (QPointF& p : poly)
            p.rx() += (p.y() - line.refY) * style.shear;
    }

    double minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
    for (const auto& poly : polylines) {
        for (const QPointF& rp : poly) {
            minX = std::min(minX, rp.x());
            maxX = std::max(maxX, rp.x());
            minY = std::min(minY, rp.y());
            maxY = std::max(maxY, rp.y());
        }
    }
    if (maxX < minX || maxY < minY)
        return {};

    // Renderizado a 2x (alto 96 px) y reducción suave a kInputHeight (48 px).
    constexpr int kInputHeight = TextOcrEngine::kInputHeight;
    constexpr int kMinInputWidth = TextOcrEngine::kMinInputWidth;
    constexpr int kMaxInputWidth = TextOcrEngine::kMaxInputWidth;
    constexpr int kRenderH = kInputHeight * 2;
    constexpr double kPadX = 32.0;
    const double targetContentH = double(kRenderH) - 4.0 * style.padY;
    const double contentW = std::max(1.0, maxX - minX);
    const double contentH = std::max(1.0, maxY - minY);
    const double baseScale = targetContentH / contentH;
    double scale = baseScale;
    double scaleX = scale * style.stretch;
    int renderW = int(std::ceil(contentW * scaleX + 2.0 * kPadX));
    if (renderW > kMaxInputWidth * 2) {
        renderW = kMaxInputWidth * 2;
        scaleX = double(kMaxInputWidth * 2 - 2.0 * kPadX) / contentW;
        scale = std::min(scale, scaleX);
    }
    renderW = std::max(kMinInputWidth * 2, renderW);

    const double drawW = contentW * scaleX;
    const double drawH = contentH * scale;
    const double offX = (double(renderW) - drawW) * 0.5 - minX * scaleX;
    const double offY = (double(kRenderH) - drawH) * 0.5 - minY * scale;

    QImage img(renderW, kRenderH, QImage::Format_RGB888);
    img.fill(Qt::white);

    QPainter painter(&img);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const double strokePx = std::max(1.2, (style.pen * 2.0) * std::min(1.0, scale / std::max(1e-6, baseScale)));
    const QPen pen(Qt::black, strokePx, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);

    for (const auto& poly : polylines) {
        if (poly.size() == 1) {
            const QPointF p(poly[0].x() * scaleX + offX, poly[0].y() * scale + offY);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::black);
            painter.drawEllipse(p, strokePx * 0.65, strokePx * 0.65);
            continue;
        }
        QPainterPath path;
        const QPointF p0(poly[0].x() * scaleX + offX, poly[0].y() * scale + offY);
        path.moveTo(p0);
        if (poly.size() == 2) {
            path.lineTo(poly[1].x() * scaleX + offX, poly[1].y() * scale + offY);
        } else {
            for (qsizetype i = 1; i + 1 < poly.size(); ++i) {
                const QPointF pi(poly[i].x() * scaleX + offX, poly[i].y() * scale + offY);
                const QPointF pn(poly[i + 1].x() * scaleX + offX, poly[i + 1].y() * scale + offY);
                path.quadTo(pi, 0.5 * (pi + pn));
            }
            const QPointF pl(poly.back().x() * scaleX + offX, poly.back().y() * scale + offY);
            path.lineTo(pl);
        }
        painter.setBrush(Qt::NoBrush);
        painter.setPen(pen);
        painter.drawPath(path);
    }
    painter.end();

    const int outW = std::clamp(renderW / 2, kMinInputWidth, kMaxInputWidth);
    if (xOrigin && xPerPixel) {
        *xPerPixel = double(renderW) / double(outW) / scaleX;
        *xOrigin = -offX / scaleX;
    }
    return img.scaled(outW, kInputHeight, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

struct LineBullet {
    QString strokeId;
    bool tight = false; // pegado a lo que sigue: ante una cifra es un signo menos
};

// Guion inicial de una lista. El modelo lo pierde a menudo, y en la tinta es inconfundible:
// una raya corta, a media altura, separada del resto del renglón.
std::optional<LineBullet> detectLineBullet(const QVector<Stroke>& strokes, const QSet<QString>& lineIds) {
    QVector<StrokeItem> items;
    QVector<double> heights;
    for (const auto& s : strokes) {
        if (!lineIds.contains(s.id) || !isInkStroke(s))
            continue;
        items.append({&s, computeBounds(s.points)});
        heights.append(items.back().bounds.height());
    }
    if (items.size() < 3)
        return std::nullopt;
    const double baseH = medianValue(heights);
    std::sort(items.begin(), items.end(), [](const StrokeItem& a, const StrokeItem& b) {
        return a.bounds.left() < b.bounds.left();
    });
    const QRectF bar = items.front().bounds;
    if (bar.width() < 0.25 * baseH || bar.width() > 3.2 * baseH || bar.height() > 0.35 * bar.width())
        return std::nullopt;
    double nextLeft = 1e18, top = 1e18, bottom = -1e18;
    for (qsizetype i = 1; i < items.size(); ++i) {
        const QRectF& b = items[i].bounds;
        nextLeft = std::min(nextLeft, b.left());
        if (b.left() < bar.right() + 5.0 * baseH) {
            top = std::min(top, b.top());
            bottom = std::max(bottom, b.bottom());
        }
    }
    const double gap = nextLeft - bar.right();
    const double level = (bar.center().y() - top) / std::max(1e-6, bottom - top);
    if (gap < 0.2 * baseH || level < 0.25 || level > 0.78)
        return std::nullopt;
    // Rechazar signo "=": otro trazo horizontal alineado verticalmente con la barra.
    for (qsizetype i = 1; i < items.size(); ++i) {
        const QRectF& b = items[i].bounds;
        if (b.left() > bar.right() + 0.2 * baseH)
            break;
        const bool horiz = b.width() >= 0.2 * baseH && b.height() <= 0.45 * b.width();
        const bool stacked = b.left() < bar.right() && b.right() > bar.left()
                             && std::abs(b.center().y() - bar.center().y()) <= 1.2 * baseH;
        if (horiz && stacked)
            return std::nullopt;
    }
    return LineBullet{items.front().stroke->id, gap < 0.6 * baseH};
}

// Dos puntos (":"): dos motas apiladas sin ningún otro trazo encima, debajo ni entre ellas.
LineInkHints detectColons(const QVector<Stroke>& strokes, const QSet<QString>& lineIds) {
    QVector<QRectF> dots, bodies;
    QVector<double> heights;
    for (const auto& s : strokes) {
        if (!lineIds.contains(s.id) || !isInkStroke(s))
            continue;
        const QRectF b = computeBounds(s.points);
        bodies.append(b);
        heights.append(b.height());
    }
    LineInkHints hints;
    const double tallest = heights.isEmpty() ? 0.0 : *std::max_element(heights.cbegin(), heights.cend());
    QVector<double> tall;
    for (const double h : heights) {
        if (h > 0.25 * tallest)
            tall.append(h);
    }
    const double baseH = medianValue(tall);
    if (baseH <= 0.0)
        return hints;
    hints.tolerance = 0.35 * baseH;
    QVector<QRectF> letters;
    for (const QRectF& b : bodies)
        (std::max(b.width(), b.height()) <= 0.3 * baseH ? dots : letters).append(b);
    for (qsizetype i = 0; i < dots.size(); ++i) {
        for (qsizetype j = i + 1; j < dots.size(); ++j) {
            const double dx = std::abs(dots[i].center().x() - dots[j].center().x());
            const double dy = std::abs(dots[i].center().y() - dots[j].center().y());
            if (dx > 0.25 * baseH || dy < 0.2 * baseH || dy > 1.2 * baseH)
                continue;
            const QRectF pair = dots[i].united(dots[j]);
            const bool alone = std::none_of(letters.cbegin(), letters.cend(), [&](const QRectF& b) {
                return b.left() < pair.right() + 0.02 * baseH && b.right() > pair.left() - 0.02 * baseH;
            });
            if (alone)
                hints.colonXs.append(pair.center().x());
        }
    }
    return hints;
}

} // namespace

struct TextOcrEngine::Impl {
    mutable QMutex mutex;
    std::atomic<bool> loadedAtomic{false};
    bool loaded = false;
    QString loadedModelDir;
    OrtHandle<OrtSession> session;
    QByteArray inputName{"x"};
    QByteArray outputName{"fetch_name_0"};
    QVector<QString> vocab;
    std::array<float, 256> normLut{};
    std::vector<float> inputBuf;

    Impl() {
        constexpr float kInv255 = 1.0f / 255.0f;
        for (int v = 0; v < 256; ++v)
            normLut[size_t(v)] = (float(v) * kInv255 - 0.5f) * 2.0f;
    }

    void resetLocked() {
        session.reset();
        vocab.clear();
        vocab.squeeze();
        std::vector<float>().swap(inputBuf);
        loaded = false;
        loadedAtomic.store(false, std::memory_order_release);
        loadedModelDir.clear();
        inputName = QByteArrayLiteral("x");
        outputName = QByteArrayLiteral("fetch_name_0");
    }

    bool loadModelLocked(const QString& requestedDir, QString* errorOut) {
        const QString dir = requestedDir.isEmpty() ? TextOcrEngine::defaultModelDir() : requestedDir;
        if (loaded && loadedModelDir == dir && session)
            return true;
        resetLocked();

        auto& loader = OnnxRuntimeLoader::instance();
        if (!loader.ensureLoaded(errorOut))
            return false;
        const OrtApi* api = loader.api();
        OrtEnv* env = loader.env();
        if (!api || !env) {
            if (errorOut)
                *errorOut = QStringLiteral("ONNX Runtime no inicializado.");
            return false;
        }

        const QDir modelDir(dir);
        const QString onnxPath = modelDir.filePath(QStringLiteral("rec.onnx"));
        const QString dictPath = modelDir.filePath(QStringLiteral("dict.txt"));
        if (!QFileInfo::exists(onnxPath) || !QFileInfo::exists(dictPath)) {
            if (errorOut)
                *errorOut = QStringLiteral("Falta el modelo de escritura en %1").arg(dir);
            return false;
        }

        QVector<QString> loadedVocab = loadDictLines(dictPath, errorOut);
        if (loadedVocab.size() < 2)
            return false;

        OrtSessionOptions* rawOpts = nullptr;
        if (!ortCheck(api, api->CreateSessionOptions(&rawOpts), errorOut) || !rawOpts)
            return false;
        OrtHandle<OrtSessionOptions> opts(api->ReleaseSessionOptions, rawOpts);

#ifdef Q_OS_ANDROID
        const int threads = std::clamp(QThread::idealThreadCount() / 4, 1, 2);
#else
        const int threads = std::clamp(QThread::idealThreadCount() / 2, 1, 4);
#endif
        if (!ortCheck(api, api->SetIntraOpNumThreads(opts.get(), threads), errorOut)
            || !ortCheck(api, api->SetInterOpNumThreads(opts.get(), 1), errorOut)
            || !ortCheck(api, api->SetSessionExecutionMode(opts.get(), ORT_SEQUENTIAL), errorOut)
            || !ortCheck(api, api->SetSessionGraphOptimizationLevel(opts.get(), ORT_ENABLE_ALL), errorOut)
            || !ortCheck(api, api->DisableCpuMemArena(opts.get()), errorOut)) {
            return false;
        }

#ifdef Q_OS_WIN
        const std::wstring wPath = QDir::toNativeSeparators(onnxPath).toStdWString();
        const ORTCHAR_T* modelPtr = wPath.c_str();
#else
        const QByteArray uPath = onnxPath.toUtf8();
        const ORTCHAR_T* modelPtr = uPath.constData();
#endif

        OrtSession* rawSession = nullptr;
        if (!ortCheck(api, api->CreateSession(env, modelPtr, opts.get(), &rawSession), errorOut)
            || !rawSession) {
            return false;
        }
        OrtHandle<OrtSession> newSession(api->ReleaseSession, rawSession);

        OrtAllocator* allocator = nullptr;
        if (ortCheck(api, api->GetAllocatorWithDefaultOptions(&allocator), nullptr) && allocator) {
            char* inRaw = nullptr;
            if (ortCheck(api, api->SessionGetInputName(newSession.get(), 0, allocator, &inRaw), nullptr) && inRaw) {
                inputName = QByteArray(inRaw);
                (void)allocator->Free(allocator, inRaw);
            }
            char* outRaw = nullptr;
            if (ortCheck(api, api->SessionGetOutputName(newSession.get(), 0, allocator, &outRaw), nullptr) && outRaw) {
                outputName = QByteArray(outRaw);
                (void)allocator->Free(allocator, outRaw);
            }
        }

        session = std::move(newSession);
        vocab = std::move(loadedVocab);
        loadedModelDir = dir;
        loaded = true;
        loadedAtomic.store(true, std::memory_order_release);
        return true;
    }

    // Ejecuta el modelo sobre un renglón y deja en `out` las probabilidades por paso.
    bool readLineLocked(const QImage& image, CtcReading& out, QString* errorOut) {
        out = {};
        if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
            if (errorOut)
                *errorOut = QStringLiteral("Imagen vacía para OCR de texto.");
            return false;
        }
        if (!loaded && !loadModelLocked({}, errorOut))
            return false;

        auto& loader = OnnxRuntimeLoader::instance();
        const OrtApi* api = loader.api();
        OrtMemoryInfo* memInfo = loader.cpuMemoryInfo();
        if (!api || !memInfo || !session) {
            if (errorOut)
                *errorOut = QStringLiteral("Sesión ONNX no disponible.");
            return false;
        }

        // Aplanar sobre blanco y escalar preservando proporción a alto = 48 px.
        QImage rgb;
        if (image.hasAlphaChannel()) {
            rgb = QImage(image.size(), QImage::Format_RGB888);
            rgb.fill(Qt::white);
            QPainter p(&rgb);
            p.drawImage(0, 0, image);
            p.end();
        } else {
            rgb = (image.format() == QImage::Format_RGB888)
                ? image
                : image.convertToFormat(QImage::Format_RGB888);
        }

        const int targetH = TextOcrEngine::kInputHeight;
        int targetW = std::max(TextOcrEngine::kMinInputWidth,
                               int(std::lround(double(rgb.width()) * (double(targetH) / double(rgb.height())))));
        targetW = std::min(targetW, TextOcrEngine::kMaxInputWidth);
        if (rgb.height() != targetH || rgb.width() != targetW)
            rgb = rgb.scaled(targetW, targetH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (rgb.format() != QImage::Format_RGB888)
            rgb = rgb.convertToFormat(QImage::Format_RGB888);

        const size_t plane = size_t(targetH) * size_t(targetW);
        const size_t needed = 3 * plane;
        if (inputBuf.size() != needed)
            inputBuf.resize(needed);
        float* chR = inputBuf.data();
        float* chG = inputBuf.data() + plane;
        float* chB = inputBuf.data() + 2 * plane;
        for (int y = 0; y < targetH; ++y) {
            const uint8_t* row = rgb.constScanLine(y);
            const size_t off = size_t(y) * size_t(targetW);
            for (int x = 0; x < targetW; ++x) {
                const size_t idx = off + size_t(x);
                chR[idx] = normLut[row[3 * x + 0]];
                chG[idx] = normLut[row[3 * x + 1]];
                chB[idx] = normLut[row[3 * x + 2]];
            }
        }

        const std::array<int64_t, 4> shape = {1, 3, int64_t(targetH), int64_t(targetW)};
        OrtValue* rawIn = nullptr;
        if (!ortCheck(api,
                      api->CreateTensorWithDataAsOrtValue(memInfo,
                                                           inputBuf.data(),
                                                           inputBuf.size() * sizeof(float),
                                                           shape.data(),
                                                           shape.size(),
                                                           ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
                                                           &rawIn),
                      errorOut)
            || !rawIn) {
            return false;
        }
        OrtHandle<OrtValue> inTensor(api->ReleaseValue, rawIn);

        const char* inNames[] = {inputName.constData()};
        const char* outNames[] = {outputName.constData()};
        const OrtValue* inPtrs[] = {inTensor.get()};
        OrtValue* rawOut = nullptr;
        if (!ortCheck(api,
                      api->Run(session.get(), nullptr, inNames, inPtrs, 1, outNames, 1, &rawOut),
                      errorOut)
            || !rawOut) {
            return false;
        }
        OrtHandle<OrtValue> outTensor(api->ReleaseValue, rawOut);

        OrtTensorTypeAndShapeInfo* rawInfo = nullptr;
        if (!ortCheck(api, api->GetTensorTypeAndShape(outTensor.get(), &rawInfo), errorOut) || !rawInfo)
            return false;
        OrtHandle<OrtTensorTypeAndShapeInfo> outInfo(api->ReleaseTensorTypeAndShapeInfo, rawInfo);

        size_t dimCount = 0;
        if (!ortCheck(api, api->GetDimensionsCount(outInfo.get(), &dimCount), errorOut) || dimCount != 3) {
            if (errorOut)
                *errorOut = QStringLiteral("Forma de salida inesperada en modelo de escritura.");
            return false;
        }
        std::array<int64_t, 3> dims{};
        if (!ortCheck(api, api->GetDimensions(outInfo.get(), dims.data(), dimCount), errorOut))
            return false;
        const int64_t steps = dims[1];
        const int64_t classes = dims[2];
        if (steps <= 0 || classes <= 0)
            return true;

        void* rawData = nullptr;
        if (!ortCheck(api, api->GetTensorMutableData(outTensor.get(), &rawData), errorOut) || !rawData)
            return false;
        const float* probs = static_cast<const float*>(rawData);

        // Detectar si la salida ya son probabilidades [0..1] o logits crudos.
        bool needsSoftmax = false;
        const int64_t sampleSteps = std::min<int64_t>(steps, 4);
        for (int64_t t = 0; t < sampleSteps && !needsSoftmax; ++t) {
            const float* row = probs + t * classes;
            for (int64_t c = 0; c < classes; ++c) {
                if (row[c] > 1.02f || row[c] < -0.02f) {
                    needsSoftmax = true;
                    break;
                }
            }
        }

        out.steps = int(steps);
        out.classes = int(classes);
        out.probs.assign(probs, probs + steps * classes);
        if (needsSoftmax) {
            for (int64_t t = 0; t < steps; ++t) {
                float* row = out.probs.data() + t * classes;
                const float top = *std::max_element(row, row + classes);
                float sum = 0.0f;
                for (int64_t c = 0; c < classes; ++c)
                    sum += (row[c] = std::exp(row[c] - top));
                for (int64_t c = 0; c < classes; ++c)
                    row[c] /= sum;
            }
        }
        return true;
    }

    // Lee un renglón de tinta: lo dibuja de varias maneras, combina las lecturas y repasa el texto.
    bool readHandwrittenLine(const QVector<Stroke>& strokes, QSet<QString> ids, QString& text,
                             QStringList& alternatives, double& confidence, QString* errorOut) {
        text.clear();
        alternatives.clear();
        confidence = 0.0;
        const std::optional<LineBullet> bullet = detectLineBullet(strokes, ids);
        if (bullet)
            ids.remove(bullet->strokeId);
        const PreparedLine prepared = prepareLine(strokes, ids);
        if (prepared.polylines.isEmpty())
            return true;

        std::vector<CtcReading> readings;
        {
            QMutexLocker locker(&mutex);
            for (const RasterStyle& style : kRasterStyles) {
                double xOrigin = 0.0;
                double xPerPixel = 1.0;
                const QImage img = renderLine(prepared, style, &xOrigin, &xPerPixel);
                if (img.isNull())
                    return true;
                CtcReading reading;
                if (!readLineLocked(img, reading, errorOut))
                    return false;
                if (reading.steps <= 0)
                    return true;
                reading.xPerStep = xPerPixel * double(img.width()) / double(reading.steps);
                reading.xOrigin = xOrigin + reading.xPerStep * 0.5;
                readings.push_back(std::move(reading));
                if (readings.size() == 1 && isReadingConclusive(readings.front(), vocab))
                    break; // letra clara: no hace falta leerla más veces
            }
        }
        const FusedLine fused = fuseSpanishReadings(readings, vocab, detectColons(strokes, ids));
        confidence = fused.confidence;
        // La fusión ya decidió las palabras: el corrector solo repasa saludos, cifras y espacios.
        for (const QString& line : fused.alternatives) {
            const QVector<OcrCharHypothesis> settled(line.size(), {QString(), 1.0, {}});
            QString fixed = correctRecognizedSpanishLine(line, settled);
            if (fixed.isEmpty())
                continue;
            if (bullet)
                fixed.prepend(bullet->tight && fixed.front().isDigit() ? QStringLiteral("-")
                                                                       : QStringLiteral("- "));
            if (!alternatives.contains(fixed))
                alternatives.append(fixed);
        }
        if (!alternatives.isEmpty())
            text = alternatives.first();
        return true;
    }

    bool recognizeLineLocked(const QImage& image,
                             QString& outText,
                             double& outConfidence,
                             QString* errorOut,
                             bool applySpanishCorrection) {
        outText.clear();
        outConfidence = 0.0;
        CtcReading reading;
        if (!readLineLocked(image, reading, errorOut))
            return false;
        const float* probs = reading.probs.data();
        const int64_t steps = reading.steps;
        const int64_t classes = reading.classes;

        QString rawText;
        QVector<OcrCharHypothesis> rawHyps;
        double confSum = 0.0;
        int emitted = 0;
        int64_t prevId = 0;
        const auto isAllowedSpanishClass = [&](int64_t c) {
            if (c <= 0 || c >= vocab.size())
                return false;
            const QString& tok = vocab[qsizetype(c)];
            if (tok.size() != 1)
                return true;
            const ushort u = tok.front().unicode();
            if (u >= 0x20 && u <= 0x7E)
                return true;
            static const QString kExtra = QStringLiteral("áéíóúüñÁÉÍÓÚÜÑ¿¡°′″·×÷±−–—«»€");
            return kExtra.contains(tok.front());
        };
        for (int64_t t = 0; t < steps; ++t) {
            const float* row = probs + t * classes;
            int64_t bestId = 0;
            float bestVal = row[0];
            std::array<std::pair<int64_t, float>, 3> topAlts = {{{-1, -1e30f}, {-1, -1e30f}, {-1, -1e30f}}};
            if (applySpanishCorrection) {
                for (int64_t c = 1; c < classes; ++c) {
                    if (!isAllowedSpanishClass(c))
                        continue;
                    const float v = row[c];
                    if (v > bestVal) {
                        if (bestId != 0 && bestId < vocab.size()) {
                            topAlts[2] = topAlts[1];
                            topAlts[1] = topAlts[0];
                            topAlts[0] = {bestId, bestVal};
                        }
                        bestVal = v;
                        bestId = c;
                    } else if (c < vocab.size() && v > topAlts[2].second) {
                        if (v > topAlts[0].second) {
                            topAlts[2] = topAlts[1];
                            topAlts[1] = topAlts[0];
                            topAlts[0] = {c, v};
                        } else if (v > topAlts[1].second) {
                            topAlts[2] = topAlts[1];
                            topAlts[1] = {c, v};
                        } else {
                            topAlts[2] = {c, v};
                        }
                    }
                }
            } else {
                for (int64_t c = 1; c < classes; ++c) {
                    if (row[c] > bestVal) {
                        bestVal = row[c];
                        bestId = c;
                    }
                }
            }
            if (bestId != 0 && bestId != prevId && bestId < vocab.size()) {
                const auto probOf = [](float v) { return std::clamp(double(v), 0.0, 1.0); };
                const double bestProb = probOf(bestVal);
                const QString bestTok = vocab.at(qsizetype(bestId));

                OcrCharHypothesis hyp;
                hyp.best = bestTok;
                hyp.bestProb = bestProb;
                if (applySpanishCorrection && bestProb < 0.992) {
                    for (const auto& alt : topAlts) {
                        if (alt.first <= 0 || alt.first >= vocab.size())
                            continue;
                        const double p = probOf(alt.second);
                        if (p < 0.01)
                            continue;
                        hyp.alts.append({vocab.at(qsizetype(alt.first)), p});
                    }
                }

                rawText += bestTok;
                for (qsizetype k = 0; k < bestTok.size(); ++k)
                    rawHyps.append(hyp);
                confSum += bestProb;
                ++emitted;
            }
            prevId = bestId;
        }

        QString cleanedText;
        QVector<OcrCharHypothesis> cleanedHyps;
        cleanOcrTextWithHyps(rawText, rawHyps, cleanedText, cleanedHyps);
        outText = applySpanishCorrection ? correctRecognizedSpanishLine(cleanedText, cleanedHyps)
                                         : cleanedText;
        outConfidence = emitted > 0 ? (confSum / double(emitted)) : 0.0;
        return true;
    }
};

TextOcrEngine& TextOcrEngine::instance() {
    static TextOcrEngine engine;
    return engine;
}

TextOcrEngine::TextOcrEngine() {
    // Garantiza que OnnxRuntimeLoader se construya antes y se destruya después que este singleton.
    (void)OnnxRuntimeLoader::instance();
    m_impl = std::make_unique<Impl>();
}

TextOcrEngine::~TextOcrEngine() = default;

QString TextOcrEngine::defaultModelDir() {
    const QString envOverride = qEnvironmentVariable("FINILY_TEXT_OCR_MODEL_DIR").trimmed();
    if (!envOverride.isEmpty())
        return envOverride;
#ifdef Q_OS_ANDROID
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
           + QStringLiteral("/models/latin-ppocrv5");
#else
    QString genericData = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (genericData.isEmpty())
        genericData = QDir::homePath() + QStringLiteral("/.local/share");
    return genericData + QStringLiteral("/Finily/models/latin-ppocrv5");
#endif
}

bool TextOcrEngine::isRuntimeAvailable(QString* errorOut) const {
    return OnnxRuntimeLoader::instance().isAvailable(errorOut);
}

bool TextOcrEngine::isModelReady(const QString& modelDir) const {
    const QDir dir(modelDir.isEmpty() ? defaultModelDir() : modelDir);
    const QFileInfo recInfo(dir.filePath(QStringLiteral("rec.onnx")));
    const QFileInfo dictInfo(dir.filePath(QStringLiteral("dict.txt")));
    return recInfo.exists() && recInfo.isFile() && recInfo.size() >= kMinModelBytes
           && dictInfo.exists() && dictInfo.isFile() && dictInfo.size() >= kMinDictBytes;
}

bool TextOcrEngine::isModelLoaded() const {
    return m_impl->loadedAtomic.load(std::memory_order_acquire);
}

bool TextOcrEngine::loadModel(const QString& modelDir, QString* errorOut) {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->loadModelLocked(modelDir, errorOut);
}

void TextOcrEngine::unloadModel() {
    QMutexLocker locker(&m_impl->mutex);
    m_impl->resetLocked();
}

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

QImage TextOcrEngine::rasterizeLineForOcr(const QVector<Stroke>& strokes,
                                          const QSet<QString>& lineStrokeIds) {
    return renderLine(prepareLine(strokes, lineStrokeIds), kRasterStyles.front());
}

bool TextOcrEngine::recognizeLineImage(const QImage& image,
                                       QString& outText,
                                       double& outConfidence,
                                       QString* errorOut,
                                       bool applySpanishCorrection) {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->recognizeLineLocked(image, outText, outConfidence, errorOut,
                                       applySpanishCorrection);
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

TextOcrResult TextOcrEngine::recognizeParagraph(const QVector<Stroke>& strokes,
                                                const QSet<QString>& selectedIds,
                                                const HandwritingBeautifyConfig& config,
                                                const TextOcrOptions& opts) {
    QElapsedTimer timer;
    timer.start();

    const bool skipEq = opts.autoMode ? true : opts.skipTrailingEquals;
    const QVector<OcrParagraphCluster> clusters = segmentParagraphLines(
        strokes, selectedIds, opts.autoMode, skipEq, opts.worldPerScreenPx);
    if (clusters.isEmpty())
        return {false, {}, QString(), int(timer.elapsed())};

    QString loadErr;
    if (!loadModel({}, &loadErr))
        return {false, {}, loadErr, int(timer.elapsed())};

    const double minConf = opts.autoMode ? kMinAutoConfidence : kMinManualConfidence;
    struct BlockMeta {
        double firstBaseline = 0.0;
        double refBaselineY = 0.0;
        double charWeight = 1.0;
    };
    QVector<TextOcrBlock> blocks;
    QVector<BlockMeta> blockMetas;

    for (const auto& cluster : clusters) {
        QStringList lineTexts;
        QVector<OcrLineSegment> acceptedLines;
        QVector<QStringList> lineAltsList;
        double confSum = 0.0;
        int lineCount = 0;
        QSet<QString> consumedIds;

        for (const auto& line : cluster.lines) {
            QVector<SuperscriptMark> marks = detectSuperscriptMarks(strokes, line.strokeIds);
            QSet<QString> ocrStrokeIds = line.strokeIds;
            for (const auto& mark : marks) {
                ocrStrokeIds.remove(mark.strokeId);
                for (const QString& extraId : mark.extraStrokeIds)
                    ocrStrokeIds.remove(extraId);
            }
            if (ocrStrokeIds.isEmpty())
                continue;

            QString text;
            QStringList lineAlts;
            double conf = 0.0;
            QString err;
            bool ok = m_impl->readHandwrittenLine(strokes, ocrStrokeIds, text, lineAlts, conf, &err);
            // Un "°" o un "′" solo tienen sentido tras una cifra o una letra suelta. Si caen en medio
            // de una palabra, esa tinta era una letra ("tengo" -> "teng°"): se devuelve y se relee.
            if (ok && !marks.isEmpty() && !marksFitText(text, marks)) {
                marks.clear();
                ocrStrokeIds = line.strokeIds;
                ok = m_impl->readHandwrittenLine(strokes, ocrStrokeIds, text, lineAlts, conf, &err);
            }
            if (!ok) {
                if (blocks.isEmpty() && lineTexts.isEmpty())
                    return {false, {}, err, int(timer.elapsed())};
                continue;
            }
            if (text.isEmpty() || conf < minConf || (opts.autoMode && isIsolatedPunctuation(text)))
                continue;
            if (!marks.isEmpty()) {
                text = injectSuperscriptMarks(text, marks);
                for (QString& alt : lineAlts)
                    alt = injectSuperscriptMarks(alt, marks);
            }
            if (opts.autoMode && looksLikeMathOrIsolatedSymbol(text))
                continue;

            if (lineAlts.isEmpty())
                lineAlts.append(text);
            else if (lineAlts.first() != text)
                lineAlts.prepend(text);

            lineTexts.append(text);
            acceptedLines.append(line);
            lineAltsList.append(std::move(lineAlts));
            confSum += conf;
            ++lineCount;
            consumedIds.unite(line.strokeIds);
        }

        if (lineTexts.isEmpty())
            continue;

        const QColor ink = dominantInkColor(strokes, consumedIds);
        BlockMeta meta;
        TextOcrBlock block;
        block.item = buildParagraphTextItem(cluster, acceptedLines, lineTexts, ink, config,
                                            opts.paperStepWorld, opts.worldPerScreenPx,
                                            &meta.firstBaseline, &meta.refBaselineY);
        double weight = 0.0;
        for (const QChar ch : block.item.text) {
            if (!ch.isSpace())
                weight += 1.0;
        }
        meta.charWeight = std::max(1.0, weight);
        block.consumedStrokeIds = std::move(consumedIds);
        block.confidence = confSum / double(lineCount);
        block.rawText = block.item.text;
        block.alternatives.append(block.item.text);
        for (qsizetype i = 0; i < lineAltsList.size() && block.alternatives.size() < 4; ++i) {
            for (const QString& alt : lineAltsList[i]) {
                if (alt == lineTexts[i])
                    continue;
                QStringList variant = lineTexts;
                variant[i] = alt;
                const QString joined = variant.join(QLatin1Char('\n'));
                if (!block.alternatives.contains(joined))
                    block.alternatives.append(joined);
                if (block.alternatives.size() >= 4)
                    break;
            }
        }
        blocks.append(std::move(block));
        blockMetas.append(meta);
    }

    if (blocks.isEmpty())
        return {false, {}, QString(), int(timer.elapsed())};

    // Unificar fontSize entre bloques adyacentes del mismo párrafo cuando sus tamaños son comparables
    // (sin agrandar anotaciones deliberadamente pequeñas junto a un título).
    if (config.followWriting && blocks.size() >= 2) {
        const qsizetype nb = blocks.size();
        QVector<qsizetype> parent(nb);
        for (qsizetype i = 0; i < nb; ++i)
            parent[i] = i;
        auto findRoot = [&](qsizetype x) {
            while (parent[x] != x) {
                parent[x] = parent[parent[x]];
                x = parent[x];
            }
            return x;
        };
        auto unite = [&](qsizetype a, qsizetype b) {
            a = findRoot(a);
            b = findRoot(b);
            if (a != b)
                parent[b] = a;
        };
        for (qsizetype i = 0; i < nb; ++i) {
            for (qsizetype j = i + 1; j < nb; ++j) {
                const double fsA = blocks[i].item.fontSize;
                const double fsB = blocks[j].item.fontSize;
                const double maxFs = std::max(fsA, fsB);
                const double minFs = std::max(1e-3, std::min(fsA, fsB));
                if (maxFs / minFs > 1.50)
                    continue;
                const QRectF& a = blocks[i].item.bounds;
                const QRectF& b = blocks[j].item.bounds;
                const double vGap = std::max({0.0, a.top() - b.bottom(), b.top() - a.bottom()});
                if (vGap > 4.5 * maxFs)
                    continue;
                const bool hOverlap = std::min(a.right(), b.right()) >= std::max(a.left(), b.left());
                const bool leftAligned = std::abs(a.left() - b.left()) <= 4.0 * maxFs;
                if (hOverlap || leftAligned)
                    unite(i, j);
            }
        }
        QHash<qsizetype, QVector<qsizetype>> comps;
        for (qsizetype i = 0; i < nb; ++i)
            comps[findRoot(i)].append(i);
        constexpr double kRefPx = 64.0;
        for (auto it = comps.cbegin(); it != comps.cend(); ++it) {
            if (it.value().size() < 2)
                continue;
            QVector<std::pair<double, double>> samples;
            samples.reserve(it.value().size());
            for (qsizetype idx : it.value())
                samples.append({blocks[idx].item.fontSize, blockMetas[idx].charWeight});
            const double unifiedFs = weightedMedian(samples);
            for (qsizetype idx : it.value()) {
                auto& item = blocks[idx].item;
                item.fontSize = unifiedFs;
                item.pos.setY(blockMetas[idx].firstBaseline
                              - blockMetas[idx].refBaselineY * (unifiedFs / kRefPx));
                item.bounds = computeTextWorldBounds(item);
            }
        }
    }

    return {true, std::move(blocks), QString(), int(timer.elapsed())};
}

} // namespace finily
