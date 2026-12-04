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

    const double mapX = targetRect.width() / double(image.width());
    const double mapY = targetRect.height() / double(image.height());
    auto pxRectToWorld = [&](const QRectF& r) -> QRectF {
        return QRectF(targetRect.left() + r.left() * mapX,
                      targetRect.top() + r.top() * mapY,
                      r.width() * mapX,
                      r.height() * mapY);
    };

    const QColor txtColor = options.textColor.isValid()
        ? options.textColor
        : (options.vectorize.inkColor.isValid() ? options.vectorize.inkColor : QColor(QStringLiteral("#f8fafc")));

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
    if (options.allowOcrLabels &&
        (options.mode == ImageExtractMode::GeometryWithLabels || options.mode == ImageExtractMode::FullProblem) &&
        !vec.shapes.isEmpty() && !vec.labelRegions.isEmpty() && (mathReady || hwReady)) {
        const QRectF diag = vec.detectedDiagramRect;
        const double padDiag = std::max(28.0, 0.22 * std::hypot(diag.width(), diag.height()));
        const QRectF diagZone = diag.adjusted(-padDiag, -padDiag, padDiag, padDiag);

        QVector<VectorizeLabelRegion> labels;
        for (const VectorizeLabelRegion& lr : vec.labelRegions) {
            if (!diagZone.intersects(lr.rectPx))
                continue;
            if (lr.rectPx.width() > diag.width() * 0.65 || lr.rectPx.height() > diag.height() * 0.45)
                continue;
            labels.push_back(lr);
            if (labels.size() >= 18)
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

        for (const VectorizeLabelRegion& lr : labels) {
            const QRectF& tb = lr.rectPx;
            const QImage baseCrop = !lr.cleanCrop.isNull()
                ? lr.cleanCrop
                : image.copy(tb.toAlignedRect().adjusted(-2, -2, 2, 2).intersected(image.rect()));
            if (baseCrop.isNull() || baseCrop.width() < 4 || baseCrop.height() < 6)
                continue;

            const double aspect = tb.width() / std::max(1.0, tb.height());
            const bool compactSingleBox = (aspect >= 0.35 && aspect <= 1.55 && tb.height() <= diag.height() * 0.24);
            const bool wideWordBox = (aspect >= 2.6);
            const QImage crop = prepareCropForOcr(baseCrop, baseCrop.rect(), 56);
            const QColor labelCol = (options.vectorize.preserveColors && lr.semanticColor.isValid())
                ? lr.semanticColor
                : txtColor;

            // Palabras largas anotadas en el diagrama (ej. "tangente", "radio", "centro")
            if (wideWordBox && hwReady) {
                const HandwritingOcrResult hr = hwOcr.recognizeLineImage(crop);
                if (hr.ok) {
                    const QString clean = cleanPunct(hr.text);
                    if (clean.size() >= 4 && std::all_of(clean.cbegin(), clean.cend(), [](QChar ch) {
                            return ch.isLetter() || ch.isSpace();
                        })) {
                        // Misma tipografía de libro (MicroTeX) que las letras del diagrama, no la fuente activa.
                        result.texts.append(makeLatexItem(QStringLiteral("\\text{%1}").arg(clean.simplified()),
                                                          pxRectToWorld(tb), labelCol, 14.0, 38.0, false));
                        continue;
                    }
                }
            }

            QString latex;
            // Para cajas compactas de 1 carácter (vértices A, B, C, D, M, O o incógnita x):
            // probar PP-OCRv5 primero (mucho más fiel en letras sueltas que pix2text-mfr).
            if (compactSingleBox && hwReady) {
                const HandwritingOcrResult hr = hwOcr.recognizeLineImage(crop);
                if (hr.ok) {
                    const QString clean = cleanPunct(hr.text);
                    if (clean.size() >= 1 && clean.size() <= 2) {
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

            if (latex.isEmpty() && mathReady) {
                const MathOcrResult mr = mathOcr.recognizeImageFast(crop);
                if (mr.ok) {
                    const QString clean = cleanPunct(sanitizeLabelLatex(mr.latex));
                    // Rechazar basura multi-letra (ej. "Enc") en una caja pequeña de 1 solo carácter
                    const bool looksLikeGarbage = compactSingleBox && aspect < 1.35 &&
                                                  !clean.startsWith(QLatin1Char('\\')) && clean.size() >= 3;
                    if (!looksLikeGarbage)
                        latex = clean;
                }
            }

            if (latex.isEmpty() && hwReady) {
                const HandwritingOcrResult hr = hwOcr.recognizeLineImage(crop);
                if (hr.ok) {
                    const QString clean = cleanPunct(sanitizeLabelLatex(hr.text));
                    const bool looksLikeGarbage = compactSingleBox && aspect < 1.35 && clean.size() >= 3;
                    if (!looksLikeGarbage)
                        latex = clean;
                }
            }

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
