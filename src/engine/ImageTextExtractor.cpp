#include "engine/ImageTextExtractor.h"

#include "core/Utils.h"
#include "engine/HandwritingOcrEngine.h"
#include "engine/MathOcrEngine.h"
#include "engine/MathRenderEngine.h"
#include "engine/TextEngine.h"

#include <QElapsedTimer>
#include <QPainter>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <vector>

namespace finily {

namespace {

bool isLightBackgroundImage(const QImage& gray) {
    if (gray.isNull() || gray.width() < 2 || gray.height() < 2)
        return true;
    const int W = gray.width();
    const int H = gray.height();
    std::vector<int> samples;
    const int stepX = std::max(1, W / 32);
    const int stepY = std::max(1, H / 32);
    samples.reserve(size_t((W / stepX + 1) * (H / stepY + 1)));
    for (int y = 0; y < H; y += stepY) {
        const uchar* row = gray.constScanLine(y);
        for (int x = 0; x < W; x += stepX)
            samples.push_back(int(row[x]));
    }
    if (samples.empty())
        return true;
    const size_t mid = samples.size() / 2;
    std::nth_element(samples.begin(), samples.begin() + mid, samples.end());
    return samples[mid] >= 115;
}

double fitLatexFontSize(const QString& latex, const QRectF& boxWorld, double minPx, double maxPx) {
    const QSizeF refSz = measureLatexFormula(latex, 32.0, true);
    double fitted = 28.0;
    if (refSz.isValid() && refSz.height() > 2.0) {
        const double byH = 32.0 * (std::max(12.0, boxWorld.height()) / refSz.height());
        const double byW = (refSz.width() > 2.0)
            ? 32.0 * (std::max(12.0, boxWorld.width()) / refSz.width())
            : byH;
        fitted = std::min(byH, byW * 1.30);
    }
    return std::clamp(fitted, minPx, maxPx);
}

double fitPlainFontSize(const QString& text, int fontFamily, const QRectF& boxWorld, double minPx, double maxPx) {
    const QFontMetricsF fm(textFont(32.0, fontFamily, false, false));
    const double refH = (fm.capHeight() > 4.0) ? fm.capHeight() : fm.ascent();
    double fitted = 22.0;
    if (refH > 1.0)
        fitted = 32.0 * (std::max(10.0, boxWorld.height()) / refH);
    const double refW = fm.horizontalAdvance(text);
    if (refW > 4.0 && boxWorld.width() > 8.0)
        fitted = std::min(fitted, 32.0 * (boxWorld.width() / refW) * 1.12);
    return std::clamp(fitted, minPx, maxPx);
}

// Limpia artefactos típicos de OCR matemático en etiquetas cortas (p. ej. "A ." -> "A", espacios extra).
QString sanitizeLabelLatex(const QString& raw) {
    QString s = raw.trimmed();
    if (s.isEmpty())
        return {};
    static const QRegularExpression kOuterMath(QStringLiteral(R"(^\$+|\$+$)"));
    s.remove(kOuterMath);
    s = s.trimmed();
    if (s.size() > 48)
        return {};
    // Quitar envoltorios de estilo que el OCR añade a etiquetas cortas (\boldsymbol{A} -> A, \mathrm{B} -> B)
    // para que todas las letras de vértice tengan el mismo peso e itálica matemática.
    static const QRegularExpression kStyleWrap(
        QStringLiteral(R"(\\(?:boldsymbol|mathbf|mathrm|mathit|mathsf|bm|textbf|textit|textrm)\s*\{([^{}]*)\})"));
    for (int guard = 0; guard < 4 && s.contains(kStyleWrap); ++guard)
        s.replace(kStyleWrap, QStringLiteral("\\1"));
    s = s.trimmed();
    // Descartar ruido puro de puntuación suelta (".", ",", "-", "'")
    bool hasAlphaNumOrCmd = false;
    for (QChar ch : s) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('\\')) {
            hasAlphaNumOrCmd = true;
            break;
        }
    }
    return hasAlphaNumOrCmd ? s : QString();
}

bool isOptionListPrefix(const QString& raw) {
    const QString s = raw.trimmed();
    if (s.isEmpty())
        return false;
    static const QRegularExpression kOptionPrefix(
        QStringLiteral(R"(^\s*\(?[a-eA-E1-9]\s*\))"));
    if (kOptionPrefix.match(s).hasMatch())
        return true;
    static const QRegularExpression kInlineOptions(
        QStringLiteral(R"(\b[a-eA-E]\s*\)\s*\d)"));
    return kInlineOptions.match(s).hasMatch();
}

bool isStatementOrOptionText(const QString& raw) {
    QString s = raw.trimmed();
    if (s.isEmpty())
        return false;
    static const QRegularExpression kTextWrap(QStringLiteral(R"(\\text\s*\{([^{}]*)\})"));
    s.replace(kTextWrap, QStringLiteral("\\1"));
    s = s.trimmed();
    if (isOptionListPrefix(s))
        return true;
    static const QRegularExpression kStatementWords(
        QStringLiteral(R"(\b(?:calcular|calcule|hallar|halle|determinar|determine|encontrar|encuentre|triangulos?|triángulos?|problema|ejercicio|solucion|solución|respuesta|alternativas?|geometria|geometría)\b)"),
        QRegularExpression::CaseInsensitiveOption);
    return kStatementWords.match(s).hasMatch();
}

bool looksLikeShortAngleOrVarLabel(const QString& clean, bool insideAngleMarker) {
    if (clean.isEmpty() || clean.size() > 14)
        return false;
    // 1-3 dígitos con indicador opcional de grado: "80°", "120°", "150°", "40°", "30o", "80^o"
    static const QRegularExpression kDegNum(
        QStringLiteral(R"(^\d{1,3}\s*(?:°|º|[oO]|\^\s*\{?\s*(?:o|O|\\circ)\s*\}?)?$)"));
    if (kDegNum.match(clean).hasMatch())
        return true;
    // Variable simple con coeficiente e indicador opcional de grado: "x°", "xo", "x o", "2x°", "3x"
    static const QRegularExpression kVarDeg(
        QStringLiteral(R"(^[1-9]?\s*[a-zA-Z]\s*(?:°|º|[oO]|\^\s*\{?\s*(?:o|O|\\circ)\s*\}?)?$)"));
    if (kVarDeg.match(clean).hasMatch())
        return true;
    // "x0" / "X 0" dentro de un marcador de ángulo suele ser "x°" mal leído
    if (insideAngleMarker) {
        static const QRegularExpression kXZero(QStringLiteral(R"(^[1-9]?\s*[xX]\s*0$)"));
        if (kXZero.match(clean).hasMatch())
            return true;
    }
    // Expresión lineal simple de ángulo: "x+10°", "2x-20°", "x+30o"
    static const QRegularExpression kLinearDeg(
        QStringLiteral(R"(^[0-9]*\s*[a-zA-Z]\s*[+-]\s*\d{1,3}\s*(?:°|º|[oO])?$)"));
    return kLinearDeg.match(clean).hasMatch();
}

QString sanitizeAngleLabelLatex(const QString& raw, bool insideAngleMarker, bool nearAngle) {
    QString s = raw.trimmed();
    if (s.isEmpty())
        return {};

    // Normalizar símbolos de grado Unicode y exponentes ^o / ^{o} / ^{\circ} -> ^\circ
    static const QRegularExpression kUnicodeDeg(QStringLiteral(R"(\^?\s*[°º])"));
    s.replace(kUnicodeDeg, QStringLiteral("^\\circ"));
    static const QRegularExpression kCaretO(QStringLiteral(R"(\^\s*\{?\s*(?:o|O|\\circ)\s*\}?)"));
    s.replace(kCaretO, QStringLiteral("^\\circ"));

    // Convertir 'o'/'O' final tras 1-3 dígitos (ej. "80o", "120o", "40 o") -> "80^\circ"
    static const QRegularExpression kDigitsTrailingO(QStringLiteral(R"(^(\d{1,3})\s*[oO]$)"));
    s.replace(kDigitsTrailingO, QStringLiteral("\\1^\\circ"));
    static const QRegularExpression kExprDigitsTrailingO(QStringLiteral(R"(([+-]\s*\d{1,3})\s*[oO]$)"));
    if (insideAngleMarker || nearAngle)
        s.replace(kExprDigitsTrailingO, QStringLiteral("\\1^\\circ"));

    // Convertir "xo", "x o", "X o", "2xo" (y "x0"/"X 0" si está en ángulo) -> "x^\circ" / "2x^\circ"
    if (insideAngleMarker || nearAngle) {
        static const QRegularExpression kXTrailingO(QStringLiteral(R"(^([1-9]?)\s*[xX]\s*[oO]$)"));
        s.replace(kXTrailingO, QStringLiteral("\\1x^\\circ"));
        static const QRegularExpression kXTrailingZero(QStringLiteral(R"(^([1-9]?)\s*[xX]\s*0$)"));
        if (insideAngleMarker)
            s.replace(kXTrailingZero, QStringLiteral("\\1x^\\circ"));
    }

    // Normalizar "X^\circ" -> "x^\circ" y quitar espacios antes de ^\circ
    static const QRegularExpression kUpperXDeg(QStringLiteral(R"(^([1-9]?)\s*X\s*\^\\circ$)"));
    s.replace(kUpperXDeg, QStringLiteral("\\1x^\\circ"));
    static const QRegularExpression kSpaceBeforeCirc(QStringLiteral(R"(\s+\^\\circ)"));
    s.replace(kSpaceBeforeCirc, QStringLiteral("^\\circ"));

    return s.trimmed();
}

// Heurística rápida para decidir si un renglón reconocido como texto plano parece prosa real en español
// (en cuyo caso conviene conservarlo como texto editable o combinado) vs fórmula pura (mejor en LaTeX).
bool looksLikeNaturalProse(const QString& text) {
    const QString t = text.trimmed();
    if (t.size() < 8)
        return false;
    const QStringList words = t.split(QRegularExpression(QStringLiteral(R"(\s+)")), Qt::SkipEmptyParts);
    if (words.size() < 3)
        return false;
    int realWords = 0;
    int mathSymbols = 0;
    for (const QString& w : words) {
        int letters = 0;
        for (QChar ch : w) {
            if (ch.isLetter())
                ++letters;
            else if (QStringLiteral("=+-*/^√∫∑<>≤≥≠°").contains(ch))
                ++mathSymbols;
        }
        if (letters >= 3)
            ++realWords;
    }
    return realWords >= 2 && realWords >= mathSymbols;
}

TextItem makeLatexItem(const QString& latex,
                       const QRectF& boxWorld,
                       const QColor& color,
                       double minFont,
                       double maxFont,
                       bool alignLeft = false) {
    TextItem item;
    item.id = freshId();
    item.text = latex;
    item.color = color;
    item.isLatex = true;
    item.fontSize = fitLatexFontSize(latex, boxWorld, minFont, maxFont);
    const QSizeF rendered = measureLatexFormula(latex, item.fontSize, true);
    if (rendered.isValid() && rendered.width() > 0.0 && rendered.height() > 0.0) {
        const double x = alignLeft ? boxWorld.left() : (boxWorld.center().x() - rendered.width() * 0.5);
        const double y = boxWorld.center().y() - rendered.height() * 0.5;
        item.pos = QPointF(x, y);
    } else {
        item.pos = boxWorld.topLeft();
    }
    item.bounds = computeTextWorldBounds(item);
    return item;
}

TextItem makePlainTextItem(const QString& text,
                           const QRectF& boxWorld,
                           const QColor& color,
                           int fontFamily,
                           double minFont,
                           double maxFont) {
    TextItem item;
    item.id = freshId();
    item.text = text;
    item.color = color;
    item.isLatex = false;
    item.fontFamilyIndex = std::clamp(fontFamily, 0, 9);
    item.fontSize = fitPlainFontSize(text, item.fontFamilyIndex, boxWorld, minFont, maxFont);
    item.pos = boxWorld.topLeft();
    const QRectF rawB = computeTextWorldBounds(item);
    if (!rawB.isEmpty())
        item.pos.ry() += (boxWorld.center().y() - rawB.center().y());
    item.bounds = computeTextWorldBounds(item);
    return item;
}

} // namespace

QVector<QRect> segmentImageTextLines(const QImage& image, const QRect& excludePxRect) {
    QVector<QRect> lines;
    if (image.isNull() || image.width() < 8 || image.height() < 8)
        return lines;

    const QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
    const int W = gray.width();
    const int H = gray.height();
    const bool lightBg = isLightBackgroundImage(gray);

    // Calcular contraste por fila excluyendo excludePxRect
    std::vector<int> rowCounts(size_t(H), 0);
    std::vector<int> rowMinX(size_t(H), W);
    std::vector<int> rowMaxX(size_t(H), -1);

    const QRect excl = excludePxRect.isValid() ? excludePxRect.adjusted(-4, -4, 4, 4) : QRect();
    for (int y = 0; y < H; ++y) {
        const uchar* row = gray.constScanLine(y);
        for (int x = 0; x < W; ++x) {
            if (!excl.isEmpty() && excl.contains(x, y))
                continue;
            const int lum = int(row[x]);
            const bool isInk = lightBg ? (lum < 195) : (lum > 75);
            if (isInk) {
                rowCounts[size_t(y)]++;
                rowMinX[size_t(y)] = std::min(rowMinX[size_t(y)], x);
                rowMaxX[size_t(y)] = std::max(rowMaxX[size_t(y)], x);
            }
        }
    }

    // Extraer bandas horizontales contiguas con tinta
    struct Band {
        int y0 = 0, y1 = 0;
        int x0 = 0, x1 = 0;
        int inkPx = 0;
    };
    QVector<Band> rawBands;
    int y = 0;
    while (y < H) {
        if (rowCounts[size_t(y)] < 2) {
            ++y;
            continue;
        }
        Band b;
        b.y0 = y;
        b.y1 = y;
        b.x0 = rowMinX[size_t(y)];
        b.x1 = rowMaxX[size_t(y)];
        b.inkPx = rowCounts[size_t(y)];
        ++y;
        while (y < H && rowCounts[size_t(y)] >= 2) {
            b.y1 = y;
            b.x0 = std::min(b.x0, rowMinX[size_t(y)]);
            b.x1 = std::max(b.x1, rowMaxX[size_t(y)]);
            b.inkPx += rowCounts[size_t(y)];
            ++y;
        }
        if (b.x1 >= b.x0 && b.inkPx >= 10)
            rawBands.push_back(b);
    }

    if (rawBands.isEmpty())
        return lines;

    // Fusionar bandas separadas por un hueco vertical muy pequeño (tildes, puntos de 'i',
    // numerador/denominador de una fracción o subíndices)
    QVector<Band> merged;
    merged.push_back(rawBands.first());
    for (int i = 1; i < rawBands.size(); ++i) {
        Band& prev = merged.last();
        const Band& cur = rawBands[i];
        const int gap = cur.y0 - prev.y1 - 1;
        const int prevH = prev.y1 - prev.y0 + 1;
        const int curH = cur.y1 - cur.y0 + 1;
        const bool tinyAccent = (prevH <= 7 || curH <= 7);
        const int maxMergeGap = tinyAccent ? 7 : std::clamp(int(std::min(prevH, curH) * 0.28), 3, 8);
        if (gap <= maxMergeGap) {
            prev.y1 = cur.y1;
            prev.x0 = std::min(prev.x0, cur.x0);
            prev.x1 = std::max(prev.x1, cur.x1);
            prev.inkPx += cur.inkPx;
        } else {
            merged.push_back(cur);
        }
    }

    lines.reserve(merged.size());
    for (const Band& b : merged) {
        const int bw = b.x1 - b.x0 + 1;
        const int bh = b.y1 - b.y0 + 1;
        if (bw >= 6 && bh >= 6)
            lines.push_back(QRect(b.x0, b.y0, bw, bh));
    }
    return lines;
}

QImage prepareCropForOcr(const QImage& image, const QRect& cropRect, int targetMinHeight) {
    if (image.isNull())
        return {};
    const QRect safeRect = cropRect.isValid()
        ? cropRect.intersected(image.rect())
        : image.rect();
    if (safeRect.width() < 2 || safeRect.height() < 2)
        return {};

    QImage sub = image.copy(safeRect).convertToFormat(QImage::Format_Grayscale8);
    const int W = sub.width();
    const int H = sub.height();
    const bool lightBg = isLightBackgroundImage(sub);

    // Normalizar polaridad (tinta oscura sobre blanco puro) y estirar contraste [p5..p95] -> [0..255]
    int minV = 255, maxV = 0;
    for (int y = 0; y < H; ++y) {
        const uchar* row = sub.constScanLine(y);
        for (int x = 0; x < W; ++x) {
            const int v = lightBg ? int(row[x]) : (255 - int(row[x]));
            minV = std::min(minV, v);
            maxV = std::max(maxV, v);
        }
    }
    const double span = std::max(24.0, double(maxV - minV));
    QImage norm(W, H, QImage::Format_Grayscale8);
    for (int y = 0; y < H; ++y) {
        const uchar* src = sub.constScanLine(y);
        uchar* dst = norm.scanLine(y);
        for (int x = 0; x < W; ++x) {
            const int v = lightBg ? int(src[x]) : (255 - int(src[x]));
            double s = std::clamp((double(v - minV) / span) * 255.0, 0.0, 255.0);
            // Aclarar el fondo residual a blanco puro para máxima nitidez OCR
            if (s > 218.0)
                s = 255.0;
            dst[x] = uchar(qRound(s));
        }
    }

    // Escalar cajitas pequeñas para que pix2text-mfr / PP-OCRv5 las lean nítidas
    const int minH = std::clamp(targetMinHeight, 24, 128);
    if (norm.height() < minH) {
        const double scale = std::min(4.0, double(minH) / double(std::max(1, norm.height())));
        norm = norm.scaled(std::max(4, qRound(norm.width() * scale)),
                           std::max(4, qRound(norm.height() * scale)),
                           Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }

    // Añadir margen blanco limpio alrededor
    const int pad = std::clamp(norm.height() / 4, 10, 24);
    QImage padded(norm.width() + 2 * pad, norm.height() + 2 * pad, QImage::Format_RGB32);
    padded.fill(Qt::white);
    QPainter p(&padded);
    p.drawImage(pad, pad, norm);
    p.end();
    return padded;
}

ImageExtractResult extractContentFromImage(const QImage& image,
                                           const QRectF& targetRect,
                                           const ImageExtractOptions& options) {
    QElapsedTimer timer;
    timer.start();

    ImageExtractResult result;
    if (image.isNull() || targetRect.width() <= 1.0 || targetRect.height() <= 1.0) {
        result.error = QStringLiteral("Imagen vacía o área inválida");
        return result;
    }

    const QColor txtColor = options.textColor.isValid()
        ? options.textColor
        : (options.vectorize.inkColor.isValid() ? options.vectorize.inkColor : QColor(QStringLiteral("#f8fafc")));

    const double mapX = targetRect.width() / double(image.width());
    const double mapY = targetRect.height() / double(image.height());
    auto pxRectToWorld = [&](const QRectF& r) -> QRectF {
        return QRectF(targetRect.left() + r.left() * mapX,
                      targetRect.top() + r.top() * mapY,
                      r.width() * mapX,
                      r.height() * mapY);
    };

    auto& mathOcr = MathOcrEngine::instance();
    auto& hwOcr = HandwritingOcrEngine::instance();
    const bool mathReady = mathOcr.isRuntimeAvailable() && mathOcr.isModelReady();
    const bool hwReady = hwOcr.isRuntimeAvailable() && hwOcr.isModelReady();

    // 1) Modo solo LaTeX / Texto desde imagen
    if (options.mode == ImageExtractMode::LatexOnly) {
        if (!mathReady && !hwReady) {
            result.error = QStringLiteral("Falta descargar el modelo OCR matemático");
            result.elapsedMs = timer.elapsed();
            return result;
        }

        const QVector<QRect> lineRects = segmentImageTextLines(image);
        if (lineRects.isEmpty()) {
            result.error = QStringLiteral("No se detectó texto ni fórmulas en la imagen");
            result.elapsedMs = timer.elapsed();
            return result;
        }

        // Si hay una sola banda o la imagen es compacta (una fórmula/matriz/fracción única),
        // pasarla entera al reconocedor matemático para no partir fracciones o sistemas.
        if (lineRects.size() == 1 || double(image.height()) / std::max(1, image.width()) < 0.42) {
            QRect uni = lineRects.first();
            for (const QRect& r : lineRects)
                uni = uni.united(r);
            const QImage crop = prepareCropForOcr(image, uni, 64);
            if (mathReady) {
                const MathOcrResult mr = mathOcr.recognizeImage(crop);
                if (mr.ok && !mr.latex.trimmed().isEmpty()) {
                    result.texts.append(makeLatexItem(mr.latex.trimmed(), pxRectToWorld(uni), txtColor, 18.0, 96.0));
                }
            }
            if (result.texts.isEmpty() && hwReady) {
                const HandwritingOcrResult hr = hwOcr.recognizeLineImage(crop);
                if (hr.ok && !hr.text.trimmed().isEmpty()) {
                    result.texts.append(makePlainTextItem(hr.text.trimmed(), pxRectToWorld(uni), txtColor,
                                                          options.plainFontFamily, 14.0, 72.0));
                }
            }
        } else {
            // Varios renglones: reconocer cada renglón conservando su posición vertical real
            for (const QRect& lr : lineRects) {
                const QRectF wBox = pxRectToWorld(lr);
                const QImage crop = prepareCropForOcr(image, lr, 52);
                const double aspect = double(lr.width()) / std::max(1, lr.height());
                bool emitted = false;

                // Si parece un renglón largo de prosa y el modelo de texto está disponible, probar primero
                if (hwReady && aspect >= 5.0) {
                    const HandwritingOcrResult hr = hwOcr.recognizeLineImage(crop);
                    if (hr.ok && looksLikeNaturalProse(hr.text)) {
                        result.texts.append(makePlainTextItem(hr.text.trimmed(), wBox, txtColor,
                                                              options.plainFontFamily, 14.0, 56.0));
                        emitted = true;
                    }
                }
                if (!emitted && mathReady) {
                    const MathOcrResult mr = mathOcr.recognizeImage(crop);
                    if (mr.ok && !mr.latex.trimmed().isEmpty()) {
                        result.texts.append(makeLatexItem(mr.latex.trimmed(), wBox, txtColor, 16.0, 72.0, true));
                        emitted = true;
                    }
                }
                if (!emitted && hwReady) {
                    const HandwritingOcrResult hr = hwOcr.recognizeLineImage(crop);
                    if (hr.ok && !hr.text.trimmed().isEmpty()) {
                        result.texts.append(makePlainTextItem(hr.text.trimmed(), wBox, txtColor,
                                                              options.plainFontFamily, 14.0, 56.0));
                    }
                }
            }
        }

        result.ok = !result.texts.isEmpty();
        if (!result.ok)
            result.error = QStringLiteral("No se pudo reconocer ninguna fórmula ni texto");
        result.elapsedMs = timer.elapsed();
        return result;
    }

    // 2) Modos con vectorización geométrica (GeometryOnly, GeometryWithLabels, FullProblem)
    const VectorizeResult vec = vectorizeGeometryFromImage(image, targetRect, options.vectorize);
    result.shapes = vec.shapes;
    result.detectedDiagramRect = vec.detectedDiagramRect;

    // 2a) Extraer etiquetas matemáticas dentro/cerca del diagrama (A, B, C, x, 30°, 2x+10°)
    // Solo cuando se solicitan etiquetas explícitamente (GeometryWithLabels / FullProblem) y el OCR está listo.
    const bool wantLabels =
        (options.mode == ImageExtractMode::GeometryWithLabels || options.mode == ImageExtractMode::FullProblem);
    if (wantLabels && options.allowOcrLabels && (mathReady || hwReady)
        && !vec.shapes.isEmpty() && !vec.labelRegions.isEmpty()) {
        QVector<QRectF> islands = vec.detectedDiagramRects;
        if (islands.isEmpty() && vec.detectedDiagramRect.isValid())
            islands.push_back(vec.detectedDiagramRect);

        QVector<VectorizeLabelRegion> labels;
        QVector<QRectF> labelIslands;
        for (const VectorizeLabelRegion& lr : vec.labelRegions) {
            bool matched = false;
            QRectF matchedIsland;
            for (const QRectF& island : islands) {
                if (!island.isValid() || island.width() <= 1.0 || island.height() <= 1.0)
                    continue;
                const double pad = std::clamp(0.08 * std::hypot(island.width(), island.height()), 12.0, 28.0);
                const QRectF zone = island.adjusted(-pad, -pad, pad, pad);
                if (zone.intersects(lr.rectPx) &&
                    lr.rectPx.width() <= island.width() * 0.55 &&
                    lr.rectPx.height() <= island.height() * 0.35) {
                    matched = true;
                    matchedIsland = island;
                    break;
                }
            }
            if (!matched)
                continue;
            labels.push_back(lr);
            labelIslands.push_back(matchedIsland);
            if (labels.size() >= 28)
                break;
        }

        auto cleanPunct = [](QString s) -> QString {
            s = s.trimmed();
            while (s.endsWith(QLatin1Char('.')) || s.endsWith(QLatin1Char(',')) || s.endsWith(QLatin1Char(':')))
                s.chop(1);
            return s.trimmed();
        };

        auto isSingleLatinLetter = [](const QString& s) -> bool {
            return s.size() == 1 && ((s[0] >= QLatin1Char('A') && s[0] <= QLatin1Char('Z')) ||
                                     (s[0] >= QLatin1Char('a') && s[0] <= QLatin1Char('z')));
        };

        for (int li = 0; li < labels.size(); ++li) {
            const VectorizeLabelRegion& lr = labels[li];
            const QRectF& islandRef = labelIslands[li];
            const QRectF& tb = lr.rectPx;
            const QImage baseCrop = !lr.cleanCrop.isNull()
                ? lr.cleanCrop
                : image.copy(tb.toAlignedRect().adjusted(-2, -2, 2, 2).intersected(image.rect()));
            if (baseCrop.isNull() || baseCrop.width() < 4 || baseCrop.height() < 6)
                continue;

            const QColor labelCol = (options.vectorize.preserveColors && lr.semanticColor.isValid())
                ? lr.semanticColor
                : txtColor;

            bool emittedText = false;
            bool rejectedAsNoise = false;

            const double aspect = tb.width() / std::max(1.0, tb.height());
            const bool compactSingleBox = (aspect >= 0.35 && aspect <= 1.55 && tb.height() <= islandRef.height() * 0.24);
            const bool shortNumericAngleBox = (aspect >= 0.45 && aspect <= 2.4 && tb.height() <= 48.0);
            const bool wideWordBox = (aspect >= 2.6);
            const QImage crop = prepareCropForOcr(baseCrop, baseCrop.rect(), 56);

            bool hwTried = false;
            HandwritingOcrResult cachedHw;
            auto getHwOcr = [&]() -> const HandwritingOcrResult& {
                if (!hwTried) {
                    hwTried = true;
                    cachedHw = hwOcr.recognizeLineImage(crop);
                }
                return cachedHw;
            };

            // Palabras largas anotadas en el diagrama (ej. "tangente", "radio", "centro")
            if (wideWordBox && hwReady) {
                const HandwritingOcrResult& hr = getHwOcr();
                if (hr.ok) {
                    const QString clean = cleanPunct(hr.text);
                    if (isOptionListPrefix(clean) ||
                        (options.mode == ImageExtractMode::GeometryWithLabels && isStatementOrOptionText(clean))) {
                        rejectedAsNoise = true;
                    } else if (clean.size() >= 4 && std::all_of(clean.cbegin(), clean.cend(), [](QChar ch) {
                            return ch.isLetter() || ch.isSpace();
                        })) {
                        // Misma tipografía de libro (MicroTeX) que las letras del diagrama, no la fuente activa.
                        result.texts.append(makeLatexItem(QStringLiteral("\\text{%1}").arg(clean.simplified()),
                                                          pxRectToWorld(tb), labelCol, 14.0, 38.0, false));
                        emittedText = true;
                    }
                }
            }

            if (!emittedText && !rejectedAsNoise) {
                QString latex;
                // Para cajas cortas numéricas/angulares (80°, 120°, 150°, 40°, x°) o de 1 carácter (A, B, C, x):
                // probar PP-OCRv5 primero (mucho más fiel en ángulos y letras sueltas que pix2text-mfr,
                // que tiende a alucinar \infty sobre 80°).
                if ((shortNumericAngleBox || compactSingleBox) && hwReady) {
                    const HandwritingOcrResult& hr = getHwOcr();
                    if (hr.ok) {
                        const QString clean = cleanPunct(hr.text);
                        if (isOptionListPrefix(clean) ||
                            (options.mode == ImageExtractMode::GeometryWithLabels && isStatementOrOptionText(clean))) {
                            rejectedAsNoise = true;
                        } else if (shortNumericAngleBox && looksLikeShortAngleOrVarLabel(clean, lr.insideAngleMarker)) {
                            latex = clean;
                        } else if (compactSingleBox && clean.size() >= 1 && clean.size() <= 2) {
                            bool allAlphaNum = true;
                            for (QChar ch : clean) {
                                if (!ch.isLetterOrNumber() && ch != QLatin1Char('\'')) {
                                    allAlphaNum = false;
                                    break;
                                }
                            }
                            if (allAlphaNum)
                                latex = clean;
                        }
                    }
                }

                if (!rejectedAsNoise && latex.isEmpty() && mathReady) {
                    const MathOcrResult mr = mathOcr.recognizeImageFast(crop);
                    if (mr.ok) {
                        const QString clean = cleanPunct(sanitizeLabelLatex(mr.latex));
                        if (isOptionListPrefix(clean) ||
                            (options.mode == ImageExtractMode::GeometryWithLabels && isStatementOrOptionText(clean))) {
                            rejectedAsNoise = true;
                        } else {
                            // Rechazar alucinación \infty en etiquetas pequeñas o dentro de ángulos
                            const bool isInftyHallucination =
                                (lr.insideAngleMarker || shortNumericAngleBox) &&
                                clean.contains(QStringLiteral("\\infty"));
                            // Rechazar basura multi-letra (ej. "Enc") en una caja pequeña de 1 solo carácter
                            const bool looksLikeGarbage = compactSingleBox && aspect < 1.35 &&
                                                          !clean.startsWith(QLatin1Char('\\')) && clean.size() >= 3;
                            if (!isInftyHallucination && !looksLikeGarbage)
                                latex = clean;
                        }
                    }
                }

                if (!rejectedAsNoise && latex.isEmpty() && hwReady) {
                    const HandwritingOcrResult& hr = getHwOcr();
                    if (hr.ok) {
                        const QString clean = cleanPunct(sanitizeLabelLatex(hr.text));
                        if (isOptionListPrefix(clean) ||
                            (options.mode == ImageExtractMode::GeometryWithLabels && isStatementOrOptionText(clean))) {
                            rejectedAsNoise = true;
                        } else {
                            const bool looksLikeGarbage = compactSingleBox && aspect < 1.35 &&
                                                          !looksLikeShortAngleOrVarLabel(clean, lr.insideAngleMarker) &&
                                                          clean.size() >= 3;
                            if (!looksLikeGarbage)
                                latex = clean;
                        }
                    }
                }

                if (!rejectedAsNoise && !latex.isEmpty()) {
                    // Rechazar alternativas (a), b), 1), ...) y encabezados/enunciados colados cerca del diagrama
                    if (isOptionListPrefix(latex) ||
                        (options.mode == ImageExtractMode::GeometryWithLabels && isStatementOrOptionText(latex))) {
                        rejectedAsNoise = true;
                    } else {
                        // Normalizar etiquetas de ángulo (80° / 80o / 30^o -> 80^\circ, xo / x o -> x^\circ)
                        latex = sanitizeAngleLabelLatex(latex, lr.insideAngleMarker, shortNumericAngleBox);

                        // Regla geométrica de vértices: una letra latina suelta junto a un vértice/punto/tangencia
                        // (y fuera del interior de un ángulo) se normaliza a MAYÚSCULA (ej. 'b' -> 'B', 'c' -> 'C').
                        if (lr.isVertexCandidate && isSingleLatinLetter(latex)) {
                            const QChar ch = latex[0];
                            if (ch.isLower() && ch != QLatin1Char('x') && ch != QLatin1Char('y') && ch != QLatin1Char('z'))
                                latex = QString(ch.toUpper());
                        }

                        // Incógnita dentro de la abertura de un ángulo marcado: la x itálica pequeña suele leerse
                        // como 'r', 'c', 'rc', 'r c', 'X' o '×'. En esa posición la lectura geométrica es 'x'.
                        if (lr.insideAngleMarker && compactSingleBox) {
                            QString k = latex;
                            k.remove(QLatin1Char(' '));
                            static const QStringList kXLike = {QStringLiteral("x"), QStringLiteral("X"), QStringLiteral("r"),
                                                               QStringLiteral("c"), QStringLiteral("rc"), QStringLiteral("re"),
                                                               QStringLiteral("k"), QStringLiteral("\\times"), QStringLiteral("×"),
                                                               QStringLiteral("\\chi"), QStringLiteral("\\varkappa")};
                            if (kXLike.contains(k))
                                latex = QStringLiteral("x");
                        }

                        if (!latex.isEmpty()) {
                            result.texts.append(makeLatexItem(latex, pxRectToWorld(tb), labelCol, 14.0, 44.0, false));
                            emittedText = true;
                        }
                    }
                }
            }
        }
    }

    // 2b) En modo FullProblem, extraer también los renglones de enunciado fuera del diagrama
    if (options.mode == ImageExtractMode::FullProblem && (mathReady || hwReady || !options.nativePdfText.trimmed().isEmpty())) {
        const QRect exclDiag = vec.detectedDiagramRect.isValid()
            ? vec.detectedDiagramRect.toAlignedRect().adjusted(-8, -8, 8, 8)
            : QRect();
        const QVector<QRect> outerLines = segmentImageTextLines(image, exclDiag);

        if (!options.nativePdfText.trimmed().isEmpty() && outerLines.isEmpty()) {
            // Si el PDF entregó texto nativo limpio pero no detectamos bandas externas, colocarlo arriba
            const QRectF topBox(targetRect.left(), targetRect.top(), targetRect.width(),
                                std::min(120.0, targetRect.height() * 0.35));
            result.texts.append(makePlainTextItem(options.nativePdfText.trimmed(), topBox, txtColor,
                                                  options.plainFontFamily, 16.0, 32.0));
        } else {
            for (const QRect& lr : outerLines) {
                const QRectF wBox = pxRectToWorld(lr);
                const QImage crop = prepareCropForOcr(image, lr, 52);
                const double aspect = double(lr.width()) / std::max(1, lr.height());
                bool emitted = false;
                if (hwReady && aspect >= 4.2) {
                    const HandwritingOcrResult hr = hwOcr.recognizeLineImage(crop);
                    if (hr.ok && looksLikeNaturalProse(hr.text)) {
                        result.texts.append(makePlainTextItem(hr.text.trimmed(), wBox, txtColor,
                                                              options.plainFontFamily, 14.0, 48.0));
                        emitted = true;
                    }
                }
                if (!emitted && mathReady) {
                    const MathOcrResult mr = mathOcr.recognizeImage(crop);
                    if (mr.ok && !mr.latex.trimmed().isEmpty()) {
                        result.texts.append(makeLatexItem(mr.latex.trimmed(), wBox, txtColor, 16.0, 64.0, true));
                        emitted = true;
                    }
                }
                if (!emitted && hwReady) {
                    const HandwritingOcrResult hr = hwOcr.recognizeLineImage(crop);
                    if (hr.ok && !hr.text.trimmed().isEmpty()) {
                        result.texts.append(makePlainTextItem(hr.text.trimmed(), wBox, txtColor,
                                                              options.plainFontFamily, 14.0, 48.0));
                    }
                }
            }
        }
    }

    result.ok = !result.shapes.isEmpty() || !result.texts.isEmpty();
    if (!result.ok)
        result.error = QStringLiteral("No se detectaron figuras ni texto reconocible en la imagen");
    result.elapsedMs = timer.elapsed();
    return result;
}

} // namespace finily
