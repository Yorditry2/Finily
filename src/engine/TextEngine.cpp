#include "engine/TextEngine.h"

#include "core/FontCatalog.h"
#include "core/Utils.h"
#include "engine/MathRenderEngine.h"

#include <QPainter>
#include <QFontMetricsF>
#include <QTextLayout>
#include <QTextOption>

#include <algorithm>
#include <cmath>
#include <limits>

namespace finily {
namespace {

double safeSize(double size) {
    return std::isfinite(size) ? std::clamp(size, 0.25, 1000.0) : 22.0;
}

double safeLineHeight(double value) {
    return std::isfinite(value) ? std::clamp(value, 0.7, 3.0) : 1.22;
}

double safeLetterSpacing(double value) {
    return std::isfinite(value) ? std::clamp(value, -50.0, 100.0) : 0.0;
}

// QFont::setPixelSize() cuantiza a enteros; para tamaños de mundo pequeños
// (p. ej. al escribir con zoom alto), medimos y extraemos contornos a 64 px
// y escalamos en coma flotante para evitar saltos de tamaño y glifos gruesos.
constexpr double kSmallFontThresholdPx = 32.0;
constexpr double kSmallFontRefPx = 64.0;

QFont richFont(const TextItem& item, double* scaleOut = nullptr) {
    const double size = safeSize(item.fontSize);
    const bool useRef = size < kSmallFontThresholdPx;
    const double fontPx = useRef ? kSmallFontRefPx : size;
    if (scaleOut)
        *scaleOut = useRef ? (size / kSmallFontRefPx) : 1.0;
    QFont font = makeCatalogFont(item.fontFamilyIndex, fontPx,
                                 item.bold, item.italic);
    font.setLetterSpacing(QFont::PercentageSpacing, 100.0 + safeLetterSpacing(item.letterSpacing));
    // QPainterPath::addText usa contornos vectoriales sin hinting: medir sin hinting
    // alinea QTextLayout/QFontMetricsF con el render final en Linux y Windows.
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

QPointF rotateAround(const QPointF& point, const QPointF& center, double degrees) {
    if (std::abs(degrees) < 1e-9)
        return point;
    const double a = qDegreesToRadians(degrees);
    const double c = std::cos(a);
    const double s = std::sin(a);
    const QPointF d = point - center;
    return center + QPointF(d.x() * c - d.y() * s, d.x() * s + d.y() * c);
}

QPointF localToWorld(const QPointF& local, const TextLayoutResult& layout, const TextItem& item) {
    return item.pos + rotateAround(local, layout.localCenter, item.rotationDeg);
}

struct RawSegment {
    QString text;
    bool startsParagraph = true;
};

} // namespace

TextLayoutResult layoutTextItem(const TextItem& item) {
    TextLayoutResult result;
    const double fontSize = safeSize(item.fontSize);
    if (item.isLatex) {
        const QSizeF sz = measureLatexFormula(item.text, fontSize, true);
        if (sz.isValid() && sz.width() > 0.0 && sz.height() > 0.0) {
            result.localBox = QRectF(0.0, 0.0, sz.width(), sz.height());
            result.localCenter = result.localBox.center();
            PositionedTextLine line;
            line.rawText = item.text;
            line.displayText = item.text;
            line.lineRect = result.localBox;
            line.baselinePos = QPointF(0.0, sz.height() * 0.78);
            line.lineIndex = 0;
            result.lines.append(line);
            return result;
        }
    }
    double fontScale = 1.0;
    const QFont font = richFont(item, &fontScale);
    const QFontMetricsF metrics(font);
    const double lineStep = fontSize * safeLineHeight(item.lineHeight);

    const bool hasList = item.listKind != TextListKind::None;
    double prefixIndent = 0.0;
    if (item.listKind == TextListKind::Bullet)
        prefixIndent = metrics.horizontalAdvance(QStringLiteral("•   ")) * fontScale;
    else if (item.listKind == TextListKind::Numbered)
        prefixIndent = metrics.horizontalAdvance(QStringLiteral("00.   ")) * fontScale;

    const bool wrap = std::isfinite(item.wrapWidth) && item.wrapWidth > 1.0;
    const double outerWidth = wrap ? std::max(20.0, item.wrapWidth) : 0.0;
    const double contentWidth = wrap ? std::max(10.0, outerWidth - prefixIndent) : 0.0;

    QVector<RawSegment> segments;
    if (!wrap) {
        const QStringList source = item.text.split(QLatin1Char('\n'));
        segments.reserve(source.size());
        for (const QString& line : source)
            segments.append({line, true});
    } else {
        QTextLayout layout(item.text, font);
        QTextOption option;
        option.setWrapMode(QTextOption::WordWrap);
        option.setAlignment(Qt::AlignLeft);
        layout.setTextOption(option);
        layout.beginLayout();
        while (true) {
            QTextLine line = layout.createLine();
            if (!line.isValid())
                break;
            line.setLineWidth(contentWidth / fontScale);
            const int start = int(line.textStart());
            const int length = int(line.textLength());
            const bool startsParagraph = start == 0
                || (start > 0 && start < item.text.size()
                    && item.text.at(start - 1) == QLatin1Char('\n'));
            // QTextLine::textLength() conserva espacios finales al cortar por palabra;
            // recortarlos en cortes suaves evita ensanchar lineRect y desviar Center/Right.
            QString segment = item.text.mid(start, length);
            const int end = start + length;
            if (end < item.text.size() && item.text.at(end) != QLatin1Char('\n')) {
                while (!segment.isEmpty()
                       && (segment.back() == QLatin1Char(' ')
                           || segment.back() == QLatin1Char('\t'))) {
                    segment.chop(1);
                }
            }
            segments.append({segment, startsParagraph});
        }
        layout.endLayout();
    }
    if (segments.isEmpty())
        segments.append({QString(), true});

    int number = 0;
    for (const RawSegment& segment : segments) {
        QString prefix;
        if (segment.startsParagraph) {
            if (item.listKind == TextListKind::Bullet)
                prefix = QStringLiteral("• ");
            else if (item.listKind == TextListKind::Numbered) {
                ++number;
                prefix = QString::number(number) + QStringLiteral(". ");
            }
        }
        const bool continuation = hasList && !segment.startsParagraph;
        PositionedTextLine line;
        line.rawText = segment.text;
        line.prefix = prefix;
        line.displayText = prefix + segment.text;
        line.lineIndex = int(result.lines.size());
        const double x = continuation ? prefixIndent : 0.0;
        const double top = double(line.lineIndex) * lineStep;
        line.baselinePos = QPointF(x, top + metrics.ascent() * fontScale);
        line.lineRect = QRectF(x, top, metrics.horizontalAdvance(line.displayText) * fontScale, lineStep);
        result.lines.append(line);
    }

    double maxRight = 0.0;
    for (const auto& line : result.lines)
        maxRight = std::max(maxRight, line.lineRect.right());
    const double referenceWidth = wrap ? outerWidth : maxRight;

    if (item.align != TextAlign::Left) {
        for (auto& line : result.lines) {
            double dx = referenceWidth - line.lineRect.width();
            if (item.align == TextAlign::Center)
                dx *= 0.5;
            dx = std::max(0.0, dx);
            line.lineRect.translate(dx, 0.0);
            line.baselinePos.rx() += dx;
        }
    }

    const double boxWidth = std::max(0.25, wrap ? std::max(referenceWidth, maxRight) : maxRight);
    const double boxHeight = std::max(lineStep, double(result.lines.size()) * lineStep);
    result.localBox = QRectF(0.0, 0.0, boxWidth, boxHeight);
    result.localCenter = result.localBox.center();
    return result;
}

QColor effectiveTextEffectColor(const TextItem& item, bool isDarkCanvas) {
    if (item.effectColor.isValid())
        return item.effectColor;
    switch (item.effect) {
    case TextEffect::Shadow:
        return isDarkCanvas ? QColor(0, 0, 0, 150) : QColor(15, 23, 42, 105);
    case TextEffect::Outline: {
        const QColor fill = item.color.isValid() ? item.color : QColor(QStringLiteral("#f8fafc"));
        const double luminance = 0.299 * fill.redF() + 0.587 * fill.greenF() + 0.114 * fill.blueF();
        return luminance > 0.55 ? QColor(QStringLiteral("#0f172a"))
                                : QColor(QStringLiteral("#f8fafc"));
    }
    case TextEffect::Retro3D:
        return QColor(isDarkCanvas ? QStringLiteral("#059669") : QStringLiteral("#fbbf24"));
    case TextEffect::Neon: {
        const QColor glow = item.color.isValid() ? item.color : QColor();
        const double luminance = 0.299 * glow.redF() + 0.587 * glow.greenF()
                               + 0.114 * glow.blueF();
        return glow.isValid() && luminance > 0.25 ? glow.lighter(115)
                                                  : QColor(QStringLiteral("#34d399"));
    }
    case TextEffect::Pill:
        return QColor(isDarkCanvas ? QStringLiteral("#1e293b") : QStringLiteral("#fde047"));
    case TextEffect::None:
        break;
    }
    return QColor();
}

void drawRichTextItem(QPainter& painter, const TextItem& item, bool isDarkCanvas, double written) {
    const double fontSize = safeSize(item.fontSize);
    const QColor fill = item.color.isValid() ? item.color : QColor(QStringLiteral("#f8fafc"));
    if (item.isLatex) {
        const QSizeF sz = measureLatexFormula(item.text, fontSize, true);
        if (sz.isValid() && sz.width() > 0.0 && sz.height() > 0.0) {
            const QPointF center(sz.width() * 0.5, sz.height() * 0.5);
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.translate(item.pos + center);
            if (std::abs(item.rotationDeg) > 1e-9)
                painter.rotate(item.rotationDeg);
            painter.translate(-center);
            if (written < 1.0)
                painter.setClipRect(QRectF(-fontSize, -fontSize, fontSize + sz.width() * written, sz.height() + 2.0 * fontSize),
                                    Qt::IntersectClip);
            const bool ok = drawLatexFormula(painter, QPointF(0.0, 0.0), item.text, fontSize, fill, true);
            painter.restore();
            if (ok)
                return;
        }
    }
    TextLayoutResult layout = layoutTextItem(item);
    QString halfLetter; // la que se está escribiendo, y en qué línea
    qsizetype halfLine = -1;
    double halfDone = 0.0;
    if (written < 1.0) {
        qsizetype total = 0;
        for (const auto& line : std::as_const(layout.lines))
            total += line.displayText.size();
        const double exact = double(total) * std::max(0.0, written);
        auto left = qsizetype(exact);
        for (qsizetype i = 0; i < layout.lines.size(); ++i) {
            auto& line = layout.lines[i];
            const qsizetype all = line.displayText.size();
            if (left < all) {
                if (halfLine < 0) {
                    if (left > 0 && line.displayText[left].isLowSurrogate())
                        --left;
                    halfLine = i;
                    halfDone = exact - std::floor(exact);
                    halfLetter = line.displayText.mid(left, line.displayText[left].isHighSurrogate() ? 2 : 1);
                }
                line.displayText.truncate(left);
            }
            left = std::max<qsizetype>(0, left - all);
        }
    }
    if (layout.lines.isEmpty())
        return;
    const double lineStep = fontSize * safeLineHeight(item.lineHeight);
    double fontScale = 1.0;
    const QFont font = richFont(item, &fontScale);
    const QColor effect = effectiveTextEffectColor(item, isDarkCanvas);

    QPainterPath glyphs;
    for (const auto& line : layout.lines) {
        if (!line.displayText.isEmpty())
            glyphs.addText(line.baselinePos / fontScale, font, line.displayText);
    }
    if (halfLine >= 0 && halfDone > 0.0) {
        const auto& line = layout.lines.at(halfLine);
        const QFontMetricsF metrics(font);
        const QPointF at = line.baselinePos / fontScale + QPointF(metrics.horizontalAdvance(line.displayText), 0.0);
        QPainterPath letter, seen;
        letter.setFillRule(Qt::WindingFill);
        letter.addText(at, font, halfLetter);
        const QRectF box = letter.boundingRect();
        seen.addRect(QRectF(box.topLeft(), QSizeF(box.width() * halfDone, box.height())));
        glyphs.addPath(letter.intersected(seen));
    }
    if (std::abs(fontScale - 1.0) > 1e-6)
        glyphs = QTransform::fromScale(fontScale, fontScale).map(glyphs);
    glyphs.setFillRule(Qt::WindingFill); // hay letras hechas de piezas que se pisan: sin esto, ahí salen huecos

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.translate(item.pos + layout.localCenter);
    if (std::abs(item.rotationDeg) > 1e-9)
        painter.rotate(item.rotationDeg);
    painter.translate(-layout.localCenter);

    switch (item.effect) {
    case TextEffect::None:
        painter.fillPath(glyphs, fill);
        break;
    case TextEffect::Shadow: {
        QColor near = effect;
        near.setAlphaF(0.38);
        painter.translate(0.0, fontSize * 0.10);
        painter.fillPath(glyphs, near);
        painter.translate(0.0, -fontSize * 0.10);
        QColor far = effect;
        far.setAlphaF(0.16);
        painter.translate(fontSize * 0.03, fontSize * 0.17);
        painter.fillPath(glyphs, far);
        painter.translate(-fontSize * 0.03, -fontSize * 0.17);
        painter.fillPath(glyphs, fill);
        break;
    }
    case TextEffect::Outline: {
        const QPen pen(effect, fontSize * 0.16, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.strokePath(glyphs, pen);
        painter.fillPath(glyphs, fill);
        break;
    }
    case TextEffect::Retro3D: {
        painter.save();
        painter.translate(fontSize * 0.11, fontSize * 0.11);
        painter.fillPath(glyphs, effect);
        painter.restore();
        painter.fillPath(glyphs, fill);
        break;
    }
    case TextEffect::Neon: {
        struct GlowPass { double width; double alpha; };
        const GlowPass passes[] = {{0.30, 0.10}, {0.17, 0.22}, {0.07, 0.48}};
        for (const auto& pass : passes) {
            QColor glow = effect;
            glow.setAlphaF(pass.alpha);
            painter.strokePath(glyphs, QPen(glow, fontSize * pass.width,
                                            Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        }
        painter.fillPath(glyphs, fill.lighter(125));
        break;
    }
    case TextEffect::Pill: {
        const double padX = fontSize * 0.22;
        const double padY = fontSize * 0.10;
        const double radius = fontSize * 0.28;
        painter.setPen(Qt::NoPen);
        painter.setBrush(effect);
        for (const auto& line : layout.lines) {
            QRectF rect = line.lineRect.adjusted(-padX, -padY, padX, padY);
            if (rect.isEmpty()) {
                rect = QRectF(line.baselinePos.x() - padX, line.lineRect.y() - padY,
                              padX * 2.0, lineStep);
            }
            painter.drawRoundedRect(rect, radius, radius);
        }
        painter.fillPath(glyphs, fill);
        break;
    }
    }
    painter.restore();
}

QRectF computeTextWorldBounds(const TextItem& item) {
    const TextLayoutResult layout = layoutTextItem(item);
    const double fontSize = safeSize(item.fontSize);
    double left = 0.0;
    double top = 0.0;
    double right = 0.0;
    double bottom = 0.0;
    switch (item.effect) {
    case TextEffect::Shadow:
        left = fontSize * 0.16; top = fontSize * 0.06;
        right = fontSize * 0.20; bottom = fontSize * 0.30;
        break;
    case TextEffect::Outline:
        left = top = right = bottom = fontSize * 0.09;
        break;
    case TextEffect::Retro3D:
        left = top = fontSize * 0.02;
        right = bottom = fontSize * 0.14;
        break;
    case TextEffect::Neon:
        left = top = right = bottom = fontSize * 0.31;
        break;
    case TextEffect::Pill:
        left = right = fontSize * 0.24;
        top = bottom = fontSize * 0.12;
        break;
    case TextEffect::None:
        break;
    }
    const QRectF expanded = layout.localBox.adjusted(-left, -top, right, bottom);
    QPolygonF corners;
    corners.append(localToWorld(expanded.topLeft(), layout, item));
    corners.append(localToWorld(expanded.topRight(), layout, item));
    corners.append(localToWorld(expanded.bottomRight(), layout, item));
    corners.append(localToWorld(expanded.bottomLeft(), layout, item));
    const QRectF bounds = corners.boundingRect();
    if (!std::isfinite(bounds.left()) || !std::isfinite(bounds.top())
        || !std::isfinite(bounds.width()) || !std::isfinite(bounds.height())) {
        return QRectF(item.pos, QSizeF(1.0, fontSize));
    }
    return bounds;
}

QPolygonF textOrientedQuad(const TextItem& item) {
    const TextLayoutResult layout = layoutTextItem(item);
    QPolygonF quad;
    quad.append(localToWorld(layout.localBox.topLeft(), layout, item));
    quad.append(localToWorld(layout.localBox.topRight(), layout, item));
    quad.append(localToWorld(layout.localBox.bottomRight(), layout, item));
    quad.append(localToWorld(layout.localBox.bottomLeft(), layout, item));
    return quad;
}

bool hitTestTextItem(const TextItem& item, const QPointF& worldPt, double toleranceWorld) {
    const TextLayoutResult layout = layoutTextItem(item);
    if (!std::isfinite(worldPt.x()) || !std::isfinite(worldPt.y()))
        return false;
    const double angle = qDegreesToRadians(-item.rotationDeg);
    const double ca = std::cos(angle);
    const double sa = std::sin(angle);
    const QPointF d = worldPt - (item.pos + layout.localCenter);
    // Se transforma el punto al sistema LOCAL de la caja: el ancla item.pos ya
    // está absorbida en `d`, por lo que no debe sumarse de nuevo al comparar
    // contra layout.localBox (que empieza en el origen).
    const QPointF local = layout.localCenter
                        + QPointF(d.x() * ca - d.y() * sa, d.x() * sa + d.y() * ca);
    const double tolerance = std::isfinite(toleranceWorld) ? std::abs(toleranceWorld) : 6.0;
    return layout.localBox.adjusted(-tolerance, -tolerance, tolerance, tolerance).contains(local);
}

std::optional<QVector<TextItem>> eraseTextWordsAt(const TextItem& item,
                                                  const QPointF& worldPt,
                                                  double radiusWorld) {
    if (item.isLatex || item.text.isEmpty()
        || !std::isfinite(worldPt.x()) || !std::isfinite(worldPt.y())) {
        return std::nullopt;
    }
    const double r = std::isfinite(radiusWorld) ? std::max(0.0, radiusWorld) : 0.0;
    const TextLayoutResult layout = layoutTextItem(item);
    if (layout.lines.isEmpty())
        return std::nullopt;

    const double angle = qDegreesToRadians(-item.rotationDeg);
    const double ca = std::cos(angle);
    const double sa = std::sin(angle);
    const QPointF d = worldPt - (item.pos + layout.localCenter);
    const QPointF localPt = layout.localCenter
                          + QPointF(d.x() * ca - d.y() * sa, d.x() * sa + d.y() * ca);

    if (!layout.localBox.adjusted(-r, -r, r, r).contains(localPt))
        return std::nullopt;

    double fontScale = 1.0;
    const QFont font = richFont(item, &fontScale);
    const QFontMetricsF metrics(font);
    const double ascent = metrics.ascent() * fontScale;
    const double descent = metrics.descent() * fontScale;

    struct WordSpan {
        qsizetype start = 0; // índice en line.rawText
        qsizetype end = 0;
        bool hit = false;
    };
    struct SurvivingRun {
        int lineIndex = 0;
        bool startsAtZero = false;
        bool singleRunInLine = false;
        QString text;
        QPointF localBaseline;
    };

    bool anyHit = false;
    bool anyListPrefix = (item.listKind != TextListKind::None);
    QVector<SurvivingRun> runs;

    for (const PositionedTextLine& line : layout.lines) {
        const QString& raw = line.rawText;
        QVector<WordSpan> words;
        qsizetype i = 0;
        while (i < raw.size()) {
            while (i < raw.size() && raw[i].isSpace())
                ++i;
            if (i >= raw.size())
                break;
            const qsizetype start = i;
            while (i < raw.size() && !raw[i].isSpace())
                ++i;
            words.append({start, i, false});
        }
        if (words.isEmpty())
            continue;

        QTextLayout tl(line.displayText, font);
        tl.beginLayout();
        QTextLine qline = tl.createLine();
        if (qline.isValid())
            qline.setLineWidth(1e9);
        tl.endLayout();

        const qsizetype prefixLen = line.prefix.size();
        auto cursorX = [&](qsizetype charIdx) -> double {
            if (qline.isValid())
                return line.baselinePos.x() + qline.cursorToX(int(charIdx)) * fontScale;
            return line.baselinePos.x()
                 + metrics.horizontalAdvance(line.displayText.left(charIdx)) * fontScale;
        };

        double y0 = std::max(line.lineRect.top(), line.baselinePos.y() - ascent);
        double y1 = std::min(line.lineRect.bottom(), line.baselinePos.y() + descent);
        if (y1 <= y0) {
            y0 = line.lineRect.top();
            y1 = line.lineRect.bottom();
        }

        bool lineHasHit = false;
        for (WordSpan& w : words) {
            double x0 = cursorX(prefixLen + w.start);
            double x1 = cursorX(prefixLen + w.end);
            if (x0 > x1)
                std::swap(x0, x1);
            const double nx = std::clamp(localPt.x(), x0, x1);
            const double ny = std::clamp(localPt.y(), y0, y1);
            if (std::hypot(localPt.x() - nx, localPt.y() - ny) <= r) {
                w.hit = true;
                lineHasHit = true;
                anyHit = true;
            }
        }

        // Construir tramos contiguos de palabras sobrevivientes dentro de la línea.
        struct RunSpan {
            qsizetype firstWord = 0;
            qsizetype lastWord = 0;
        };
        QVector<RunSpan> lineRuns;
        qsizetype wi = 0;
        while (wi < words.size()) {
            while (wi < words.size() && words[wi].hit)
                ++wi;
            if (wi >= words.size())
                break;
            const qsizetype first = wi;
            while (wi < words.size() && !words[wi].hit)
                ++wi;
            lineRuns.append({first, wi - 1});
        }
        if (lineRuns.isEmpty())
            continue;

        const bool singleRun = (lineRuns.size() == 1);
        for (qsizetype ri = 0; ri < lineRuns.size(); ++ri) {
            const WordSpan& fw = words[lineRuns[ri].firstWord];
            const WordSpan& lw = words[lineRuns[ri].lastWord];
            const bool keepPrefix = (ri == 0 && !line.prefix.isEmpty() && !words.front().hit);
            const QString runRaw = raw.mid(fw.start, lw.end - fw.start);
            const QString pieceText = keepPrefix ? (line.prefix + runRaw) : runRaw;
            const double anchorX = keepPrefix
                ? line.baselinePos.x()
                : cursorX(prefixLen + fw.start);
            const bool startsAtZero = (!lineHasHit || (!words.front().hit && ri == 0));
            runs.append({line.lineIndex, startsAtZero, singleRun, pieceText,
                         QPointF(anchorX, line.baselinePos.y())});
        }
    }

    if (!anyHit)
        return std::nullopt;
    if (runs.isEmpty())
        return QVector<TextItem>{};

    const bool canMergeLines = !anyListPrefix
        && !(std::isfinite(item.wrapWidth) && item.wrapWidth > 1.0)
        && item.align == TextAlign::Left;

    auto makePieceFrom = [&](const SurvivingRun& firstRun, const QString& text) {
        TextItem piece = item;
        piece.id = freshId();
        piece.text = text;
        piece.listKind = TextListKind::None;
        piece.align = TextAlign::Left;
        piece.wrapWidth = 0.0;
        const QPointF worldBaseline = localToWorld(firstRun.localBaseline, layout, item);
        const TextLayoutResult pieceLayout = layoutTextItem(piece);
        const QPointF pieceLocalBaseline = pieceLayout.lines.isEmpty()
            ? QPointF(0.0, 0.0)
            : pieceLayout.lines.first().baselinePos;
        piece.pos = worldBaseline - rotateAround(pieceLocalBaseline, pieceLayout.localCenter, piece.rotationDeg);
        piece.bounds = computeTextWorldBounds(piece);
        return piece;
    };

    QVector<TextItem> pieces;
    if (!canMergeLines) {
        pieces.reserve(runs.size());
        for (const SurvivingRun& run : runs)
            pieces.append(makePieceFrom(run, run.text));
        return pieces;
    }

    qsizetype i = 0;
    while (i < runs.size()) {
        const SurvivingRun& first = runs[i];
        QString mergedText = first.text;
        int prevLineIdx = first.lineIndex;
        if (first.singleRunInLine && first.startsAtZero) {
            qsizetype j = i + 1;
            while (j < runs.size()
                   && runs[j].singleRunInLine
                   && runs[j].startsAtZero
                   && runs[j].lineIndex == prevLineIdx + 1) {
                mergedText.append(QLatin1Char('\n'));
                mergedText.append(runs[j].text);
                prevLineIdx = runs[j].lineIndex;
                ++j;
            }
            pieces.append(makePieceFrom(first, mergedText));
            i = j;
        } else {
            pieces.append(makePieceFrom(first, mergedText));
            ++i;
        }
    }
    return pieces;
}

} // namespace finily
