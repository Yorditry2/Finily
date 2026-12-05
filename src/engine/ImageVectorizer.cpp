#include "engine/ImageVectorizer.h"
#include "core/ShapeProtocols.h"

#include "engine/GeometryEngine.h"

#include <QElapsedTimer>
#include <QUuid>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <queue>
#include <vector>

namespace finily {

namespace {

QString newId() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

double ptDist(const QPointF& a, const QPointF& b) {
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

double ptToSegDist(const QPointF& p, const QPointF& a, const QPointF& b, double* outT = nullptr) {
    const double dx = b.x() - a.x();
    const double dy = b.y() - a.y();
    const double len2 = dx * dx + dy * dy;
    if (len2 < 1e-9) {
        if (outT)
            *outT = 0.0;
        return ptDist(p, a);
    }
    const double t = std::clamp(((p.x() - a.x()) * dx + (p.y() - a.y()) * dy) / len2, 0.0, 1.0);
    if (outT)
        *outT = t;
    const QPointF proj(a.x() + t * dx, a.y() + t * dy);
    return ptDist(p, proj);
}

// Umbral de Otsu sobre el histograma de contraste [0..255]
int computeOtsuThreshold(const std::array<int, 256>& hist, int total) {
    if (total <= 0)
        return 48;
    double sumAll = 0.0;
    for (int i = 0; i < 256; ++i)
        sumAll += double(i) * double(hist[i]);

    double sumB = 0.0;
    int wB = 0;
    double maxVar = -1.0;
    int bestT = 48;
    for (int t = 0; t < 256; ++t) {
        wB += hist[t];
        if (wB == 0)
            continue;
        const int wF = total - wB;
        if (wF == 0)
            break;
        sumB += double(t) * double(hist[t]);
        const double mB = sumB / double(wB);
        const double mF = (sumAll - sumB) / double(wF);
        const double diff = mB - mF;
        const double varBetween = double(wB) * double(wF) * diff * diff;
        if (varBetween > maxVar) {
            maxVar = varBetween;
            bestT = t;
        }
    }
    return std::clamp(bestT, 18, 115);
}

// Construye máscara binaria del primer plano usando normalización local de iluminación
// mediante Imagen Integral 2D + contraste cromático RGB (inmune a sombras de fotos de libros
// y conserva trazos de colores vivos como verde, naranja o celeste, <4 ms).
std::vector<uint8_t> buildForegroundMask(const QImage& gray,
                                         const QImage& rgbWork,
                                         int& outW,
                                         int& outH,
                                         bool& outIsLightBg,
                                         int& outThresh) {
    outW = gray.width();
    outH = gray.height();
    outIsLightBg = true;
    outThresh = 48;
    if (outW < 4 || outH < 4)
        return {};

    // Mediana global en rejilla densa para detectar polaridad real y color de fondo
    std::vector<int> gridSamples;
    const bool hasRgb = !rgbWork.isNull() && rgbWork.width() == outW && rgbWork.height() == outH;
    const int stepX = std::max(2, outW / 48);
    const int stepY = std::max(2, outH / 48);
    const size_t estN = size_t((outW / stepX + 1) * (outH / stepY + 1));
    gridSamples.reserve(estN);
    for (int y = 0; y < outH; y += stepY) {
        const uchar* row = gray.constScanLine(y);
        for (int x = 0; x < outW; x += stepX)
            gridSamples.push_back(row[x]);
    }
    std::nth_element(gridSamples.begin(), gridSamples.begin() + gridSamples.size() / 2, gridSamples.end());
    const int bgLum = gridSamples.empty() ? 255 : gridSamples[gridSamples.size() / 2];
    const bool isLightBg = (bgLum >= 110);
    outIsLightBg = isLightBg;

    // Imagen integral 2D (Summed-Area Table) para media local en ventana 35x35 en O(1) por píxel
    const int stride = outW + 1;
    std::vector<uint64_t> sat(size_t(outH + 1) * size_t(stride), 0);
    for (int y = 0; y < outH; ++y) {
        const uchar* row = gray.constScanLine(y);
        uint64_t rowSum = 0;
        uint64_t* dst = sat.data() + size_t(y + 1) * size_t(stride);
        const uint64_t* prev = sat.data() + size_t(y) * size_t(stride);
        for (int x = 0; x < outW; ++x) {
            rowSum += uint64_t(row[x]);
            dst[x + 1] = prev[x + 1] + rowSum;
        }
    }

    // SAT por canal RGB: el impulso cromático se mide contra la media LOCAL (no el blanco global)
    // para que rellenos pastel uniformes (ej. cuña naranja suave de un ángulo) no se vuelvan tinta
    // y no peguen letras como «x» a los lados del ángulo.
    std::vector<uint64_t> satR, satG, satB;
    if (hasRgb) {
        satR.assign(size_t(outH + 1) * size_t(stride), 0);
        satG.assign(size_t(outH + 1) * size_t(stride), 0);
        satB.assign(size_t(outH + 1) * size_t(stride), 0);
        for (int y = 0; y < outH; ++y) {
            const QRgb* rgbRow = reinterpret_cast<const QRgb*>(rgbWork.constScanLine(y));
            uint64_t sr = 0, sg = 0, sb = 0;
            const size_t base = size_t(y + 1) * size_t(stride);
            const size_t prevBase = size_t(y) * size_t(stride);
            for (int x = 0; x < outW; ++x) {
                sr += uint64_t(qRed(rgbRow[x]));
                sg += uint64_t(qGreen(rgbRow[x]));
                sb += uint64_t(qBlue(rgbRow[x]));
                satR[base + size_t(x + 1)] = satR[prevBase + size_t(x + 1)] + sr;
                satG[base + size_t(x + 1)] = satG[prevBase + size_t(x + 1)] + sg;
                satB[base + size_t(x + 1)] = satB[prevBase + size_t(x + 1)] + sb;
            }
        }
    }
    auto boxSum = [&](const std::vector<uint64_t>& t, int x0, int y0, int x1, int y1) -> uint64_t {
        return t[size_t(y1 + 1) * size_t(stride) + size_t(x1 + 1)] - t[size_t(y0) * size_t(stride) + size_t(x1 + 1)] -
               t[size_t(y1 + 1) * size_t(stride) + size_t(x0)] + t[size_t(y0) * size_t(stride) + size_t(x0)];
    };

    constexpr int kRadius = 17; // ventana 35x35
    std::array<int, 256> hist{};
    std::vector<uint8_t> diffImg(size_t(outW) * size_t(outH), 0);
    for (int y = 0; y < outH; ++y) {
        const int y0 = std::max(0, y - kRadius);
        const int y1 = std::min(outH - 1, y + kRadius);
        const uchar* row = gray.constScanLine(y);
        const QRgb* rgbRow = hasRgb ? reinterpret_cast<const QRgb*>(rgbWork.constScanLine(y)) : nullptr;
        uint8_t* dst = diffImg.data() + size_t(y) * size_t(outW);
        for (int x = 0; x < outW; ++x) {
            const int x0 = std::max(0, x - kRadius);
            const int x1 = std::min(outW - 1, x + kRadius);
            const uint64_t sum = sat[size_t(y1 + 1) * size_t(stride) + size_t(x1 + 1)] -
                                 sat[size_t(y0) * size_t(stride) + size_t(x1 + 1)] -
                                 sat[size_t(y1 + 1) * size_t(stride) + size_t(x0)] +
                                 sat[size_t(y0) * size_t(stride) + size_t(x0)];
            const int count = (x1 - x0 + 1) * (y1 - y0 + 1);
            const int localBg = int(sum / uint64_t(std::max(1, count)));
            const int lum = int(row[x]);
            int d = isLightBg ? std::max(0, localBg - lum) : std::max(0, lum - localBg);
            // Impulso cromático para líneas de color vivo (verde, naranja, azul) sin activar rellenos pastel suaves
            if (rgbRow) {
                const QRgb px = rgbRow[x];
                const int r = qRed(px), g = qGreen(px), b = qBlue(px);
                const int chroma = std::max({r, g, b}) - std::min({r, g, b});
                if (chroma >= 44) {
                    const uint64_t cnt = uint64_t(std::max(1, count));
                    const int lr = int(boxSum(satR, x0, y0, x1, y1) / cnt);
                    const int lg = int(boxSum(satG, x0, y0, x1, y1) / cnt);
                    const int lb = int(boxSum(satB, x0, y0, x1, y1) / cnt);
                    const int localChroma = std::max({lr, lg, lb}) - std::min({lr, lg, lb});
                    // Solo trazos cuyo color destaca sobre su entorno inmediato (no rellenos uniformes)
                    if (chroma - localChroma >= 32) {
                        const int dColor = std::max({std::abs(r - lr), std::abs(g - lg), std::abs(b - lb)});
                        d = std::max(d, int(std::lround(double(dColor) * 0.72)));
                    }
                }
            }
            const int clamped = std::clamp(d, 0, 255);
            dst[x] = uint8_t(clamped);
            hist[size_t(clamped)]++;
        }
    }

    const int thresh = computeOtsuThreshold(hist, outW * outH);
    outThresh = thresh;
    std::vector<uint8_t> mask(size_t(outW) * size_t(outH), 0);
    for (size_t i = 0; i < diffImg.size(); ++i) {
        if (int(diffImg[i]) >= thresh)
            mask[i] = 1;
    }
    return mask;
}

struct Seg2D {
    QPointF a;
    QPointF b;
    LinePattern pattern = LinePattern::Solid;
    LineEnding ending = LineEnding::None;
    QColor color;
};

// Detecta zonas anchas sombreadas/achuradas (ej. muros de tierra o bloques rellenos) usando
// fondo grueso de papel (percentil 80/20 en ventana ~80x80) para no ahuecar muros anchos,
// seguido de densidad local en ventana 17x17 mediante SAT 2D.
void buildShadedRegionMasks(const QImage& gray,
                            bool isLightBg,
                            int fgThresh,
                            std::vector<uint8_t>& outCoreMask,
                            std::vector<uint8_t>& outShadedZone) {
    const int W = gray.width();
    const int H = gray.height();
    outCoreMask.assign(size_t(W) * size_t(H), 0);
    outShadedZone.assign(size_t(W) * size_t(H), 0);
    if (W < 4 || H < 4)
        return;

    constexpr int kTile = 48;
    const int gx = std::max(1, (W + kTile - 1) / kTile);
    const int gy = std::max(1, (H + kTile - 1) / kTile);
    std::vector<double> tileBg(size_t(gx * gy), isLightBg ? 255.0 : 0.0);
    std::vector<int> samples;
    samples.reserve(1681);
    for (int ty = 0; ty < gy; ++ty) {
        const int cy = qRound((ty + 0.5) * double(H) / double(gy));
        const int y0 = std::max(0, cy - 40);
        const int y1 = std::min(H - 1, cy + 40);
        for (int tx = 0; tx < gx; ++tx) {
            const int cx = qRound((tx + 0.5) * double(W) / double(gx));
            const int x0 = std::max(0, cx - 40);
            const int x1 = std::min(W - 1, cx + 40);
            samples.clear();
            for (int y = y0; y <= y1; y += 2) {
                const uchar* row = gray.constScanLine(y);
                for (int x = x0; x <= x1; x += 2)
                    samples.push_back(int(row[x]));
            }
            if (!samples.empty()) {
                const size_t qIdx = isLightBg ? (samples.size() * 4) / 5 : samples.size() / 5;
                std::nth_element(samples.begin(), samples.begin() + qIdx, samples.end());
                tileBg[size_t(ty * gx + tx)] = double(samples[qIdx]);
            }
        }
    }

    const int darkCut = std::max(46, fgThresh + 14);
    std::vector<uint8_t> darkMask(size_t(W) * size_t(H), 0);
    for (int y = 0; y < H; ++y) {
        const double fy = std::clamp((y + 0.5) * double(gy) / double(H) - 0.5, 0.0, double(std::max(0, gy - 1)));
        const int ty0 = int(std::floor(fy));
        const int ty1 = std::min(gy - 1, ty0 + 1);
        const double wy = fy - double(ty0);
        const uchar* row = gray.constScanLine(y);
        uint8_t* dst = darkMask.data() + size_t(y) * size_t(W);
        for (int x = 0; x < W; ++x) {
            const double fx = std::clamp((x + 0.5) * double(gx) / double(W) - 0.5, 0.0, double(std::max(0, gx - 1)));
            const int tx0 = int(std::floor(fx));
            const int tx1 = std::min(gx - 1, tx0 + 1);
            const double wx = fx - double(tx0);
            const double b00 = tileBg[size_t(ty0 * gx + tx0)];
            const double b10 = tileBg[size_t(ty0 * gx + tx1)];
            const double b01 = tileBg[size_t(ty1 * gx + tx0)];
            const double b11 = tileBg[size_t(ty1 * gx + tx1)];
            const double bgVal = (1.0 - wy) * ((1.0 - wx) * b00 + wx * b10) +
                                 wy * ((1.0 - wx) * b01 + wx * b11);
            const double lum = double(row[x]);
            const double d = isLightBg ? (bgVal - lum) : (lum - bgVal);
            if (d >= double(darkCut))
                dst[x] = 1;
        }
    }

    const int stride = W + 1;
    std::vector<uint32_t> sat(size_t(H + 1) * size_t(stride), 0);
    for (int y = 0; y < H; ++y) {
        uint32_t rowSum = 0;
        const uint8_t* src = darkMask.data() + size_t(y) * size_t(W);
        uint32_t* dst = sat.data() + size_t(y + 1) * size_t(stride);
        const uint32_t* prev = sat.data() + size_t(y) * size_t(stride);
        for (int x = 0; x < W; ++x) {
            rowSum += uint32_t(src[x]);
            dst[x + 1] = prev[x + 1] + rowSum;
        }
    }

    constexpr int kRad = 8; // ventana 17x17
    std::vector<uint8_t> rawCore(size_t(W) * size_t(H), 0);
    for (int y = 0; y < H; ++y) {
        const int y0 = std::max(0, y - kRad);
        const int y1 = std::min(H - 1, y + kRad);
        for (int x = 0; x < W; ++x) {
            const int x0 = std::max(0, x - kRad);
            const int x1 = std::min(W - 1, x + kRad);
            const uint32_t sum = sat[size_t(y1 + 1) * size_t(stride) + size_t(x1 + 1)] -
                                 sat[size_t(y0) * size_t(stride) + size_t(x1 + 1)] -
                                 sat[size_t(y1 + 1) * size_t(stride) + size_t(x0)] +
                                 sat[size_t(y0) * size_t(stride) + size_t(x0)];
            const int winArea = (x1 - x0 + 1) * (y1 - y0 + 1);
            if (double(sum) >= double(winArea) * 0.56)
                rawCore[size_t(y) * size_t(W) + size_t(x)] = 1;
        }
    }

    // Conservar solo bloques conexos sustanciales (área y envergadura escaladas al lienzo)
    // para jamás borrar letras gruesas o vértices cercanos como B/P/Q.
    const int minCoreArea = std::max(850, int(std::lround(0.007 * double(W) * double(H))));
    const double minCoreDiag = std::max(58.0, 0.18 * double(std::min(W, H)));
    static constexpr int dx8[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
    static constexpr int dy8[8] = {-1, -1, -1, 0, 0, 1, 1, 1};
    std::vector<uint8_t> visited(size_t(W) * size_t(H), 0);
    std::queue<int> q;
    std::vector<int> comp;
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const int idx = y * W + x;
            if (!rawCore[size_t(idx)] || visited[size_t(idx)])
                continue;
            comp.clear();
            visited[size_t(idx)] = 1;
            q.push(idx);
            int cMinX = x, cMaxX = x, cMinY = y, cMaxY = y;
            while (!q.empty()) {
                const int cur = q.front();
                q.pop();
                comp.push_back(cur);
                const int cx = cur % W;
                const int cy = cur / W;
                cMinX = std::min(cMinX, cx);
                cMaxX = std::max(cMaxX, cx);
                cMinY = std::min(cMinY, cy);
                cMaxY = std::max(cMaxY, cy);
                for (int k = 0; k < 8; ++k) {
                    const int nx = cx + dx8[k];
                    const int ny = cy + dy8[k];
                    if (nx < 0 || nx >= W || ny < 0 || ny >= H)
                        continue;
                    const int nidx = ny * W + nx;
                    if (rawCore[size_t(nidx)] && !visited[size_t(nidx)]) {
                        visited[size_t(nidx)] = 1;
                        q.push(nidx);
                    }
                }
            }
            const double cDiag = std::hypot(double(cMaxX - cMinX + 1), double(cMaxY - cMinY + 1));
            if (int(comp.size()) >= minCoreArea && cDiag >= minCoreDiag) {
                for (int cIdx : comp)
                    outCoreMask[size_t(cIdx)] = 1;
            }
        }
    }

    // Dilatación multi-fuente (radio <= 6 px) hacia outShadedZone para absorber bordes rugosos.
    std::vector<int> dist(size_t(W) * size_t(H), -1);
    std::queue<int> dq;
    for (size_t i = 0; i < outCoreMask.size(); ++i) {
        if (outCoreMask[i]) {
            dist[i] = 0;
            outShadedZone[i] = 1;
            dq.push(int(i));
        }
    }
    while (!dq.empty()) {
        const int cur = dq.front();
        dq.pop();
        const int d = dist[size_t(cur)];
        if (d >= 6)
            continue;
        const int cx = cur % W;
        const int cy = cur / W;
        for (int k = 0; k < 8; ++k) {
            const int nx = cx + dx8[k];
            const int ny = cy + dy8[k];
            if (nx < 0 || nx >= W || ny < 0 || ny >= H)
                continue;
            const int nidx = ny * W + nx;
            if (dist[size_t(nidx)] < 0) {
                dist[size_t(nidx)] = d + 1;
                outShadedZone[size_t(nidx)] = 1;
                dq.push(nidx);
            }
        }
    }
}

struct WorkLabelBox {
    QRectF rect;
    QImage cleanCrop;
    QColor semanticColor;
};

// Recorte suave para OCR: en lugar del binario de la máscara (que pierde los trazos finos de letras
// itálicas pequeñas, ej. una «x» que se convierte en «c»), mide el contraste de color de cada píxel
// cercano a la letra contra el fondo LOCAL (relleno pastel incluido) y lo pinta en escala de grises.
template <typename IsKeptFn>
QImage softenLabelCrop(const QImage& binaryCrop,
                       const QRect& ir,
                       int pad,
                       const QImage& rgbWork,
                       const std::vector<int>& labels,
                       const QVector<int>& ids,
                       IsKeptFn isKeptLabel,
                       int W,
                       int H) {
    if (rgbWork.isNull() || rgbWork.width() != W || rgbWork.height() != H)
        return binaryCrop;
    constexpr int kNear = 2;
    const QRect ext = ir.adjusted(-kNear - 2, -kNear - 2, kNear + 2, kNear + 2).intersected(QRect(0, 0, W, H));
    auto inCluster = [&](int x, int y) {
        const int lb = labels[size_t(y) * size_t(W) + size_t(x)];
        return lb > 0 && ids.contains(lb);
    };
    // Fondo local: mediana de píxeles sin tinta alrededor de la letra
    std::vector<int> rB, gB, bB;
    for (int y = ext.top(); y <= ext.bottom(); ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(rgbWork.constScanLine(y));
        for (int x = ext.left(); x <= ext.right(); ++x) {
            if (labels[size_t(y) * size_t(W) + size_t(x)] != 0)
                continue;
            rB.push_back(qRed(row[x]));
            gB.push_back(qGreen(row[x]));
            bB.push_back(qBlue(row[x]));
        }
    }
    if (rB.size() < 12)
        return binaryCrop;
    const size_t m = rB.size() / 2;
    std::nth_element(rB.begin(), rB.begin() + m, rB.end());
    std::nth_element(gB.begin(), gB.begin() + m, gB.end());
    std::nth_element(bB.begin(), bB.begin() + m, bB.end());
    const int br = rB[m], bg = gB[m], bb = bB[m];
    auto contrast = [&](QRgb px) {
        return std::max({std::abs(qRed(px) - br), std::abs(qGreen(px) - bg), std::abs(qBlue(px) - bb)});
    };
    // Contraste de referencia = percentil 75 de los píxeles de la propia letra
    std::vector<int> core;
    for (int y = ir.top(); y <= ir.bottom(); ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(rgbWork.constScanLine(y));
        for (int x = ir.left(); x <= ir.right(); ++x)
            if (inCluster(x, y))
                core.push_back(contrast(row[x]));
    }
    if (core.size() < 6)
        return binaryCrop;
    std::nth_element(core.begin(), core.begin() + (core.size() * 3) / 4, core.end());
    const double hi = std::max(40.0, double(core[(core.size() * 3) / 4]));
    const double lo = std::min(hi * 0.5, 22.0 + 0.12 * hi);

    QImage out = binaryCrop.copy();
    for (int y = ir.top() - kNear; y <= ir.bottom() + kNear; ++y) {
        if (y < 0 || y >= H)
            continue;
        const QRgb* row = reinterpret_cast<const QRgb*>(rgbWork.constScanLine(y));
        const int oy = y - ir.top() + pad;
        if (oy < 0 || oy >= out.height())
            continue;
        QRgb* dst = reinterpret_cast<QRgb*>(out.scanLine(oy));
        for (int x = ir.left() - kNear; x <= ir.right() + kNear; ++x) {
            if (x < 0 || x >= W)
                continue;
            const int ox = x - ir.left() + pad;
            if (ox < 0 || ox >= out.width())
                continue;
            const int lb = labels[size_t(y) * size_t(W) + size_t(x)];
            if (lb > 0 && isKeptLabel(lb))
                continue; // nunca copiar líneas de la figura
            bool near = false;
            for (int dy = -kNear; dy <= kNear && !near; ++dy)
                for (int dx = -kNear; dx <= kNear && !near; ++dx) {
                    const int xx = x + dx, yy = y + dy;
                    near = xx >= 0 && xx < W && yy >= 0 && yy < H && inCluster(xx, yy);
                }
            if (!near)
                continue;
            double t = std::clamp((double(contrast(row[x])) - lo) / std::max(1.0, hi - lo), 0.0, 1.0);
            if (inCluster(x, y))
                t = std::max(t, 0.75);
            const int g = qRound(255.0 - t * 239.0);
            dst[ox] = qRgb(g, g, g);
        }
    }
    return out;
}

// Filtra componentes conexas pequeñas (letras, números, ruido) conservando figuras geométricas
// y rescatando cadenas colineales de trazos pequeños (líneas punteadas o discontinuas).
QRect filterGeometryComponents(std::vector<uint8_t>& mask,
                               int W,
                               int H,
                               const QImage& rgbWork,
                               bool darkCanvas,
                               const std::vector<uint8_t>& shadedZone,
                               QVector<Seg2D>& outDashedSegs,
                               QVector<WorkLabelBox>* outLabels = nullptr,
                               QVector<QRect>* outDiagramIslands = nullptr) {
    outDashedSegs.clear();
    if (outLabels)
        outLabels->clear();
    if (outDiagramIslands)
        outDiagramIslands->clear();
    std::vector<int> labels(size_t(W) * size_t(H), 0);
    int nextLabel = 1;

    struct CompInfo {
        int minX = 0, minY = 0, maxX = 0, maxY = 0;
        int area = 0;
        double cx = 0.0, cy = 0.0;
        double ux = 1.0, uy = 0.0;
        double elongation = 1.0;
        bool keep = false;
    };
    std::vector<CompInfo> comps(1); // índice 0 sin usar

    static constexpr int dx8[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
    static constexpr int dy8[8] = {-1, -1, -1, 0, 0, 1, 1, 1};
    std::queue<int> q;

    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const int idx = y * W + x;
            if (!mask[size_t(idx)] || labels[size_t(idx)] != 0)
                continue;
            const int lbl = nextLabel++;
            CompInfo info{x, y, x, y, 0, 0.0, 0.0, 1.0, 0.0, 1.0, false};
            double sumX = 0.0, sumY = 0.0, sumXX = 0.0, sumYY = 0.0, sumXY = 0.0;
            labels[size_t(idx)] = lbl;
            q.push(idx);
            while (!q.empty()) {
                const int cur = q.front();
                q.pop();
                const int cx = cur % W;
                const int cy = cur / W;
                info.minX = std::min(info.minX, cx);
                info.maxX = std::max(info.maxX, cx);
                info.minY = std::min(info.minY, cy);
                info.maxY = std::max(info.maxY, cy);
                info.area++;
                sumX += double(cx);
                sumY += double(cy);
                sumXX += double(cx) * double(cx);
                sumYY += double(cy) * double(cy);
                sumXY += double(cx) * double(cy);
                for (int k = 0; k < 8; ++k) {
                    const int nx = cx + dx8[k];
                    const int ny = cy + dy8[k];
                    if (nx < 0 || nx >= W || ny < 0 || ny >= H)
                        continue;
                    const int nidx = ny * W + nx;
                    if (mask[size_t(nidx)] && labels[size_t(nidx)] == 0) {
                        labels[size_t(nidx)] = lbl;
                        q.push(nidx);
                    }
                }
            }
            if (info.area > 0) {
                info.cx = sumX / double(info.area);
                info.cy = sumY / double(info.area);
                const double mxx = std::max(0.0, sumXX / double(info.area) - info.cx * info.cx);
                const double myy = std::max(0.0, sumYY / double(info.area) - info.cy * info.cy);
                const double mxy = sumXY / double(info.area) - info.cx * info.cy;
                const double tr = mxx + myy;
                const double diff = mxx - myy;
                const double disc = std::sqrt(std::max(0.0, diff * diff + 4.0 * mxy * mxy));
                const double lam1 = 0.5 * (tr + disc);
                const double lam2 = 0.5 * (tr - disc);
                info.elongation = std::sqrt((lam1 + 0.25) / (lam2 + 0.25));
                const double ang = 0.5 * std::atan2(2.0 * mxy, diff);
                info.ux = std::cos(ang);
                info.uy = std::sin(ang);
            }
            comps.push_back(info);
        }
    }

    const double minSide = double(std::min(W, H));
    const double minDiag = std::max(32.0, 0.065 * minSide);
    double maxKeptDiag = 0.0;

    for (size_t i = 1; i < comps.size(); ++i) {
        CompInfo& c = comps[i];
        const int bw = c.maxX - c.minX + 1;
        const int bh = c.maxY - c.minY + 1;
        const double diag = std::hypot(double(bw), double(bh));
        const double fillRatio = double(c.area) / std::max(1.0, double(bw * bh));

        const bool isThinLine = (bw >= 30 && bh <= 8) || (bh >= 30 && bw <= 8);
        const bool isSolidBlob = (fillRatio > 0.72 && bw > 10 && bh > 10 && diag < 70.0);
        const bool isTextWord = (bh >= 8 && bh <= 26 && bw > bh * 1.4 && fillRatio > 0.24 && diag < minSide * 0.45);
        const bool isBorderFrame = (bw > W * 0.96 && bh > H * 0.96 && fillRatio < 0.06);
        const bool isEdgeStrip =
            (c.maxX <= 5 && bh > H * 0.35) || (c.minX >= W - 6 && bh > H * 0.35) ||
            (c.maxY <= 5 && bw > W * 0.35) || (c.minY >= H - 6 && bw > W * 0.35);

        if (!isSolidBlob && !isBorderFrame && !isEdgeStrip
            && (isThinLine || (diag >= minDiag && c.area >= 24 && !isTextWord))) {
            c.keep = true;
            maxKeptDiag = std::max(maxKeptDiag, diag);
        }
    }

    // Filtro anti-subrayado: si una componente conservada es una barra horizontal fina con >= 4
    // componentes pequeñas tipo texto justo encima (p. ej. "EJERCICIOS DE GEOMETRÍA"), descartarla.
    bool droppedUnderline = false;
    for (size_t i = 1; i < comps.size(); ++i) {
        CompInfo& c = comps[i];
        if (!c.keep)
            continue;
        const int bw = c.maxX - c.minX + 1;
        const int bh = c.maxY - c.minY + 1;
        const double fillRatio = double(c.area) / std::max(1.0, double(bw * bh));
        const bool isIsolatedHeaderStrip = (bh >= 9 && bh <= 22 && bw >= std::max(72, bh * 6) && fillRatio >= 0.20);
        if ((bh <= 10 && bw >= std::max(36, bh * 5)) || isIsolatedHeaderStrip) {
            bool touchesOtherGeometry = false;
            for (size_t j = 1; j < comps.size(); ++j) {
                if (j == i || !comps[j].keep)
                    continue;
                const CompInfo& oc = comps[j];
                const int hGap = std::max(0, std::max(oc.minX - c.maxX - 1, c.minX - oc.maxX - 1));
                const int vGap = std::max(0, std::max(oc.minY - c.maxY - 1, c.minY - oc.maxY - 1));
                if (hGap <= 10 && vGap <= 10) {
                    touchesOtherGeometry = true;
                    break;
                }
            }
            if (touchesOtherGeometry)
                continue;
            if (isIsolatedHeaderStrip) {
                c.keep = false;
                droppedUnderline = true;
                continue;
            }
            int textAbove = 0;
            for (size_t j = 1; j < comps.size(); ++j) {
                if (j == i)
                    continue;
                const CompInfo& tc = comps[j];
                if (tc.keep)
                    continue;
                const int tbw = tc.maxX - tc.minX + 1;
                const int tbh = tc.maxY - tc.minY + 1;
                if (tbw >= 2 && tbw <= 34 && tbh >= 4 && tbh <= 34 && tc.area >= 5 &&
                    tc.cy >= double(c.minY) - 30.0 && tc.cy <= double(c.minY) + 3.0 &&
                    tc.cx >= double(c.minX) - 8.0 && tc.cx <= double(c.maxX) + 8.0) {
                    ++textAbove;
                    if (textAbove >= 4)
                        break;
                }
            }
            if (textAbove >= 4) {
                c.keep = false;
                droppedUnderline = true;
            }
        }
    }
    if (droppedUnderline) {
        maxKeptDiag = 0.0;
        for (size_t i = 1; i < comps.size(); ++i) {
            if (!comps[i].keep)
                continue;
            const int bw = comps[i].maxX - comps[i].minX + 1;
            const int bh = comps[i].maxY - comps[i].minY + 1;
            maxKeptDiag = std::max(maxKeptDiag, std::hypot(double(bw), double(bh)));
        }
    }

    // Segunda pasada: si existe una figura geométrica dominante grande, descartar
    // componentes pequeñas aisladas (letras sueltas como "V", "t", flechitas de anotación)
    const double relMinDiag = std::max(minDiag, maxKeptDiag * 0.24);
    int dMinX = W, dMinY = H, dMaxX = -1, dMaxY = -1;
    for (size_t i = 1; i < comps.size(); ++i) {
        CompInfo& c = comps[i];
        if (!c.keep)
            continue;
        const int bw = c.maxX - c.minX + 1;
        const int bh = c.maxY - c.minY + 1;
        const double diag = std::hypot(double(bw), double(bh));
        if (diag < relMinDiag) {
            c.keep = false;
            continue;
        }
        dMinX = std::min(dMinX, c.minX);
        dMinY = std::min(dMinY, c.minY);
        dMaxX = std::max(dMaxX, c.maxX);
        dMaxY = std::max(dMaxY, c.maxY);
    }

    // Rescatar cadenas colineales de guiones/puntos antes de borrar los componentes pequeños
    const bool hasSolidDiagram = (dMaxX >= dMinX && dMaxY >= dMinY);
    const double solidDiag = hasSolidDiagram
        ? std::hypot(double(dMaxX - dMinX + 1), double(dMaxY - dMinY + 1))
        : 0.0;
    const int pad = hasSolidDiagram ? int(std::ceil(std::max(28.0, 0.14 * solidDiag))) : 0;
    const QRect expandedRoi(dMinX - pad, dMinY - pad, (dMaxX - dMinX + 1) + 2 * pad, (dMaxY - dMinY + 1) + 2 * pad);

    auto nearShadedZone = [&](double cx, double cy) -> bool {
        if (shadedZone.size() != size_t(W) * size_t(H))
            return false;
        const int ix = qRound(cx);
        const int iy = qRound(cy);
        for (int dy = -4; dy <= 4; ++dy) {
            const int ny = iy + dy;
            if (ny < 0 || ny >= H)
                continue;
            for (int dx = -4; dx <= 4; ++dx) {
                const int nx = ix + dx;
                if (nx >= 0 && nx < W && shadedZone[size_t(ny * W + nx)])
                    return true;
            }
        }
        return false;
    };

    QVector<size_t> dashCands;
    QVector<size_t> smallTextComps;
    for (size_t i = 1; i < comps.size(); ++i) {
        const CompInfo& c = comps[i];
        if (c.keep)
            continue;
        const int bw = c.maxX - c.minX + 1;
        const int bh = c.maxY - c.minY + 1;
        const double diag = std::hypot(double(bw), double(bh));
        if (c.area >= 3 && bw <= 48 && bh <= 48 && diag >= 2.0)
            smallTextComps.push_back(i);
        if (c.area >= 4 && c.area <= 320 && bw <= 48 && bh <= 48 && diag >= 3.0 && diag <= 52.0) {
            if (nearShadedZone(c.cx, c.cy))
                continue;
            if (hasSolidDiagram && !expandedRoi.contains(qRound(c.cx), qRound(c.cy)))
                continue;
            dashCands.push_back(i);
        }
    }

    std::vector<uint8_t> compIsDash(comps.size(), 0);
    struct DashedCandidate {
        Seg2D seg;
        QVector<size_t> compIds;
    };
    QVector<DashedCandidate> rawDashedSegs;
    if (dashCands.size() >= 4) {
        std::vector<bool> usedCand(size_t(dashCands.size()), false);
        for (int a = 0; a < dashCands.size(); ++a) {
            if (usedCand[size_t(a)])
                continue;
            const CompInfo& ca = comps[dashCands[a]];
            int bestCount = 0;
            QVector<int> bestRun;
            QPointF bestStart, bestEnd;
            LinePattern bestPat = LinePattern::Dashed;

            for (int b = a + 1; b < dashCands.size(); ++b) {
                if (usedCand[size_t(b)])
                    continue;
                const CompInfo& cb = comps[dashCands[b]];
                const double dx = cb.cx - ca.cx;
                const double dy = cb.cy - ca.cy;
                const double d = std::hypot(dx, dy);
                if (d < 5.0 || d > 38.0)
                    continue;
                const QPointF dir(dx / d, dy / d);

                struct ProjCand {
                    int candIdx;
                    double t;
                    double perp;
                };
                QVector<ProjCand> onLine;
                for (int k = 0; k < dashCands.size(); ++k) {
                    if (usedCand[size_t(k)])
                        continue;
                    const CompInfo& ck = comps[dashCands[k]];
                    const double vx = ck.cx - ca.cx;
                    const double vy = ck.cy - ca.cy;
                    const double perp = std::abs(vx * dir.y() - vy * dir.x());
                    if (perp <= 3.2)
                        onLine.push_back({k, vx * dir.x() + vy * dir.y(), perp});
                }
                if (onLine.size() < 4)
                    continue;
                std::sort(onLine.begin(), onLine.end(),
                          [](const ProjCand& p1, const ProjCand& p2) { return p1.t < p2.t; });

                int posA = -1;
                for (int m = 0; m < onLine.size(); ++m) {
                    if (onLine[m].candIdx == a) {
                        posA = m;
                        break;
                    }
                }
                if (posA < 0)
                    continue;

                int lo = posA;
                while (lo > 0 && (onLine[lo].t - onLine[lo - 1].t) <= 36.0)
                    --lo;
                int hi = posA;
                while (hi + 1 < onLine.size() && (onLine[hi + 1].t - onLine[hi].t) <= 36.0)
                    ++hi;

                const int count = hi - lo + 1;
                if (count < 4)
                    continue;
                const double span = onLine[hi].t - onLine[lo].t;
                if (span < 38.0)
                    continue;

                // Contar vecinos pequeños fuera del eje (bloque de texto atravesado por falsa línea).
                std::vector<bool> inChain(size_t(dashCands.size()), false);
                for (int m = lo; m <= hi; ++m)
                    inChain[size_t(onLine[m].candIdx)] = true;
                int offAxisNeighbors = 0;
                const double tLo = onLine[lo].t - 8.0;
                const double tHi = onLine[hi].t + 8.0;
                for (int k = 0; k < dashCands.size(); ++k) {
                    if (usedCand[size_t(k)] || inChain[size_t(k)])
                        continue;
                    const CompInfo& ck = comps[dashCands[k]];
                    const double vx = ck.cx - ca.cx;
                    const double vy = ck.cy - ca.cy;
                    const double tk = vx * dir.x() + vy * dir.y();
                    const double perp = std::abs(vx * dir.y() - vy * dir.x());
                    if (tk >= tLo && tk <= tHi && perp > 3.5 && perp <= 26.0)
                        ++offAxisNeighbors;
                }
                if (offAxisNeighbors >= std::max(3, count))
                    continue;

                // Para cadenas empinadas/verticales, rechazar si sus miembros forman filas horizontales de texto.
                if (std::abs(dir.y()) > 0.5) {
                    int rowsWithText = 0;
                    for (int m = lo; m <= hi; ++m) {
                        const size_t compId = dashCands[onLine[m].candIdx];
                        const CompInfo& cm = comps[compId];
                        int rowNeighbors = 0;
                        for (size_t scIdx : smallTextComps) {
                            if (scIdx == compId)
                                continue;
                            const CompInfo& cs = comps[scIdx];
                            const double adx = std::abs(cs.cx - cm.cx);
                            if (std::abs(cs.cy - cm.cy) <= 7.0 && adx > 4.0 && adx <= 26.0)
                                ++rowNeighbors;
                        }
                        if (rowNeighbors >= 2)
                            ++rowsWithText;
                    }
                    if (rowsWithText >= 2)
                        continue;
                }

                QVector<double> steps;
                QVector<int> areas;
                double sumBw = 0.0, sumBh = 0.0, sumElong = 0.0, sumMajorLen = 0.0, maxPerpErr = 0.0;
                int alignedDashes = 0;
                for (int m = lo; m <= hi; ++m) {
                    if (m > lo)
                        steps.push_back(onLine[m].t - onLine[m - 1].t);
                    maxPerpErr = std::max(maxPerpErr, onLine[m].perp);
                    const CompInfo& cm = comps[dashCands[onLine[m].candIdx]];
                    areas.push_back(cm.area);
                    const double bwD = double(cm.maxX - cm.minX + 1);
                    const double bhD = double(cm.maxY - cm.minY + 1);
                    sumBw += bwD;
                    sumBh += bhD;
                    sumMajorLen += std::abs(bwD * dir.x()) + std::abs(bhD * dir.y());
                    sumElong += cm.elongation;
                    const double align = std::abs(cm.ux * dir.x() + cm.uy * dir.y());
                    if (cm.elongation >= 1.75 && align >= 0.82)
                        ++alignedDashes;
                }
                std::sort(steps.begin(), steps.end());
                const double medStep = steps[steps.size() / 2];
                if (medStep < 5.5 || medStep > 34.0)
                    continue;
                int regularSteps = 0;
                for (double st : steps) {
                    if (st >= medStep * 0.55 && st <= medStep * 1.75)
                        ++regularSteps;
                }
                if (double(regularSteps) / double(steps.size()) < 0.75)
                    continue;

                std::sort(areas.begin(), areas.end());
                const int areaLo = std::max(1, areas[areas.size() / 10]);
                const int areaHi = areas[std::min(areas.size() - 1, (areas.size() * 9) / 10)];
                const double areaRatio = double(areaHi) / double(areaLo);

                const double avgBw = sumBw / double(count);
                const double avgBh = sumBh / double(count);
                const double avgArea = std::accumulate(areas.begin(), areas.end(), 0.0) / double(count);
                const double avgElong = sumElong / double(count);
                const double avgMajorLen = sumMajorLen / double(count);
                const bool isDashChain = (double(alignedDashes) >= double(count) * 0.75 &&
                                          avgElong >= 2.0 &&
                                          areaRatio <= 2.8 &&
                                          (avgArea / std::max(1.0, avgMajorLen)) <= 6.2);
                const bool isDotChain = (count >= 5 &&
                                         maxPerpErr <= 2.2 &&
                                         avgBw <= 6.5 &&
                                         avgBh <= 6.5 &&
                                         avgArea <= 36.0 &&
                                         areaRatio <= 2.4 &&
                                         offAxisNeighbors <= 1);
                if (!isDashChain && !isDotChain)
                    continue;

                if (count > bestCount) {
                    bestCount = count;
                    bestRun.clear();
                    for (int m = lo; m <= hi; ++m)
                        bestRun.push_back(onLine[m].candIdx);
                    const CompInfo& firstC = comps[dashCands[onLine[lo].candIdx]];
                    const CompInfo& lastC = comps[dashCands[onLine[hi].candIdx]];
                    const double firstHalf = 0.5 * std::max(1.0,
                        std::abs((firstC.maxX - firstC.minX + 1) * dir.x()) +
                        std::abs((firstC.maxY - firstC.minY + 1) * dir.y()));
                    const double lastHalf = 0.5 * std::max(1.0,
                        std::abs((lastC.maxX - lastC.minX + 1) * dir.x()) +
                        std::abs((lastC.maxY - lastC.minY + 1) * dir.y()));
                    bestStart = QPointF(ca.cx, ca.cy) + dir * (onLine[lo].t - firstHalf);
                    bestEnd = QPointF(ca.cx, ca.cy) + dir * (onLine[hi].t + lastHalf);
                    bestPat = isDashChain ? LinePattern::Dashed : LinePattern::Dotted;
                }
            }

            if (bestCount >= 4) {
                QVector<size_t> runCompIds;
                runCompIds.reserve(bestRun.size());
                for (int idx : bestRun) {
                    usedCand[size_t(idx)] = true;
                    runCompIds.push_back(dashCands[idx]);
                }
                bestStart.setX(std::clamp(bestStart.x(), 0.0, double(W - 1)));
                bestStart.setY(std::clamp(bestStart.y(), 0.0, double(H - 1)));
                bestEnd.setX(std::clamp(bestEnd.x(), 0.0, double(W - 1)));
                bestEnd.setY(std::clamp(bestEnd.y(), 0.0, double(H - 1)));
                rawDashedSegs.push_back({{bestStart, bestEnd, bestPat, LineEnding::None, {}}, std::move(runCompIds)});
            }
        }
    }

    // Agrupar SOLO componentes estructurales sólidas (keep) en islas de figura separadas
    // (nunca permitir que segmentos discontinuos creen islas independientes).
    QVector<QRect> islands;
    for (size_t i = 1; i < comps.size(); ++i) {
        const CompInfo& c = comps[i];
        if (!c.keep)
            continue;
        islands.push_back(QRect(c.minX, c.minY, c.maxX - c.minX + 1, c.maxY - c.minY + 1));
    }
    const double maxIslandGap = std::clamp(0.015 * double(std::min(W, H)), 5.0, 10.0);
    bool mergedIsland = true;
    while (mergedIsland) {
        mergedIsland = false;
        for (int i = 0; i < islands.size() && !mergedIsland; ++i) {
            for (int j = i + 1; j < islands.size() && !mergedIsland; ++j) {
                const QRect& a = islands[i];
                const QRect& b = islands[j];
                const double hGap = std::max(0.0, std::max(double(b.left()) - double(a.right() + 1),
                                                           double(a.left()) - double(b.right() + 1)));
                const double vGap = std::max(0.0, std::max(double(b.top()) - double(a.bottom() + 1),
                                                           double(a.top()) - double(b.bottom() + 1)));
                if (hGap <= maxIslandGap && vGap <= maxIslandGap) {
                    islands[i] = a.united(b);
                    islands.removeAt(j);
                    mergedIsland = true;
                }
            }
        }
    }
    // Descartar islas puramente 1D/planas (barras horizontales/separadores) o diminutas
    const int prevIslandCount = islands.size();
    islands.erase(std::remove_if(islands.begin(), islands.end(), [](const QRect& isl) {
        const bool isFlatBar = (isl.height() <= 10 && isl.width() > isl.height() * 6);
        const bool isTiny = (std::max(isl.width(), isl.height()) < 28);
        return isFlatBar || isTiny;
    }), islands.end());
    if (islands.size() != prevIslandCount) {
        for (size_t i = 1; i < comps.size(); ++i) {
            CompInfo& c = comps[i];
            if (!c.keep)
                continue;
            const QRect cr(c.minX, c.minY, c.maxX - c.minX + 1, c.maxY - c.minY + 1);
            bool covered = false;
            for (const QRect& isl : islands) {
                if (isl.intersects(cr)) {
                    covered = true;
                    break;
                }
            }
            if (!covered)
                c.keep = false;
        }
    }

    // Recomputar caja global a partir de islas sólidas válidas
    dMinX = W;
    dMinY = H;
    dMaxX = -1;
    dMaxY = -1;
    for (const QRect& isl : islands) {
        dMinX = std::min(dMinX, isl.left());
        dMinY = std::min(dMinY, isl.top());
        dMaxX = std::max(dMaxX, isl.right());
        dMaxY = std::max(dMaxY, isl.bottom());
    }

    // Conservar solo segmentos discontinuos anclados a <= 28 px de alguna isla sólida válida
    // (evita que columnas verticales de paréntesis a) b) c) d) e) generen líneas punteadas falsas).
    auto ptToRectDist = [](const QPointF& pt, const QRect& r) -> double {
        const double dx = std::max(0.0, std::max(double(r.left()) - pt.x(), pt.x() - double(r.right())));
        const double dy = std::max(0.0, std::max(double(r.top()) - pt.y(), pt.y() - double(r.bottom())));
        return std::hypot(dx, dy);
    };
    for (const DashedCandidate& dc : rawDashedSegs) {
        const QPointF mid = 0.5 * (dc.seg.a + dc.seg.b);
        bool nearSolidIsland = false;
        for (const QRect& isl : islands) {
            if (ptToRectDist(dc.seg.a, isl) <= 28.0 ||
                ptToRectDist(dc.seg.b, isl) <= 28.0 ||
                ptToRectDist(mid, isl) <= 28.0) {
                nearSolidIsland = true;
                break;
            }
        }
        if (!nearSolidIsland)
            continue;
        outDashedSegs.push_back(dc.seg);
        for (size_t cid : dc.compIds)
            compIsDash[cid] = 1;
        dMinX = std::min({dMinX, int(std::floor(dc.seg.a.x())), int(std::floor(dc.seg.b.x()))});
        dMinY = std::min({dMinY, int(std::floor(dc.seg.a.y())), int(std::floor(dc.seg.b.y()))});
        dMaxX = std::max({dMaxX, int(std::ceil(dc.seg.a.x())), int(std::ceil(dc.seg.b.x()))});
        dMaxY = std::max({dMaxY, int(std::ceil(dc.seg.a.y())), int(std::ceil(dc.seg.b.y()))});
    }

    std::sort(islands.begin(), islands.end(), [](const QRect& a, const QRect& b) {
        const int overlapY = std::min(a.bottom(), b.bottom()) - std::max(a.top(), b.top());
        const int minH = std::max(1, std::min(a.height(), b.height()));
        if (overlapY > minH / 3)
            return a.left() < b.left();
        return a.top() < b.top();
    });
    if (outDiagramIslands)
        *outDiagramIslands = islands;

    if (outLabels) {
        struct CharCluster {
            QRectF rect;
            QVector<int> ids;
        };
        QVector<CharCluster> clusters;
        for (size_t i = 1; i < comps.size(); ++i) {
            const CompInfo& c = comps[i];
            if (c.keep || compIsDash[i])
                continue;
            const int bw = c.maxX - c.minX + 1;
            const int bh = c.maxY - c.minY + 1;
            if (c.area < 5 || bw < 2 || bh < 4 || bw > 64 || bh > 52)
                continue;
            if (nearShadedZone(c.cx, c.cy))
                continue;
            if (bw <= 7 && bh <= 7 && c.area <= 32)
                continue;
            clusters.push_back({QRectF(c.minX, c.minY, bw, bh), {int(i)}});
        }
        bool merged = true;
        while (merged) {
            merged = false;
            for (int i = 0; i < clusters.size() && !merged; ++i) {
                for (int j = i + 1; j < clusters.size() && !merged; ++j) {
                    const QRectF& a = clusters[i].rect;
                    const QRectF& b = clusters[j].rect;
                    const double refH = std::max(a.height(), b.height());
                    const double hGap = std::max(0.0, std::max(b.left() - a.right(), a.left() - b.right()));
                    const double vGap = std::max(0.0, std::max(b.top() - a.bottom(), a.top() - b.bottom()));
                    const double maxHGap = std::clamp(refH * 0.65, 4.0, 16.0);
                    const double maxVGap = std::clamp(refH * 0.35, 2.0, 8.0);
                    if (hGap <= maxHGap && vGap <= maxVGap) {
                        clusters[i].rect = a.united(b);
                        clusters[i].ids += clusters[j].ids;
                        clusters.removeAt(j);
                        merged = true;
                    }
                }
            }
        }

        // Identificar columnas altas de texto/alternativas a la izquierda fuera de las islas
        std::vector<bool> inLeftTextCol(size_t(clusters.size()), false);
        const double maxLabelDist = std::clamp(0.05 * double(std::min(W, H)), 16.0, 34.0);
        if (!islands.isEmpty()) {
            auto outsideAllIslands = [&](const QRectF& r) {
                for (const QRect& isl : islands) {
                    if (r.intersects(QRectF(isl)))
                        return false;
                }
                return true;
            };
            auto nearestIslandIdx = [&](const QRectF& r, double& outDist) {
                double bestD = 1e9;
                int bestIdx = -1;
                for (int k = 0; k < islands.size(); ++k) {
                    const QRect& isl = islands[k];
                    const double dx = std::max(0.0, std::max(r.left() - double(isl.right() + 1),
                                                             double(isl.left()) - r.right()));
                    const double dy = std::max(0.0, std::max(r.top() - double(isl.bottom() + 1),
                                                             double(isl.top()) - r.bottom()));
                    const double d = std::hypot(dx, dy);
                    if (d < bestD) {
                        bestD = d;
                        bestIdx = k;
                    }
                }
                outDist = bestD;
                return bestIdx;
            };
            for (int i = 0; i < clusters.size(); ++i) {
                const QRectF& ri = clusters[i].rect;
                double distI = 0.0;
                const int nearI = nearestIslandIdx(ri, distI);
                if (nearI < 0 || !outsideAllIslands(ri) || ri.right() > double(islands[nearI].left()) + 2.0)
                    continue;
                int alignedCount = 1;
                double minY = ri.top(), maxY = ri.bottom();
                for (int j = 0; j < clusters.size(); ++j) {
                    if (i == j)
                        continue;
                    const QRectF& rj = clusters[j].rect;
                    double distJ = 0.0;
                    const int nearJ = nearestIslandIdx(rj, distJ);
                    if (nearJ < 0 || !outsideAllIslands(rj) || rj.right() > double(islands[nearJ].left()) + 2.0)
                        continue;
                    const bool sameColX = std::abs(rj.left() - ri.left()) <= 28.0 ||
                                          (std::min(ri.right(), rj.right()) - std::max(ri.left(), rj.left())) >= 6.0;
                    if (sameColX) {
                        ++alignedCount;
                        minY = std::min(minY, rj.top());
                        maxY = std::max(maxY, rj.bottom());
                    }
                }
                if (alignedCount >= 3 && (maxY - minY) >= 48.0)
                    inLeftTextCol[size_t(i)] = true;
            }
        }

        const bool hasRgb = !rgbWork.isNull() && rgbWork.width() == W && rgbWork.height() == H;
        for (int ci = 0; ci < clusters.size(); ++ci) {
            const CharCluster& cl = clusters[ci];
            if (cl.rect.width() < 5.0 || cl.rect.height() < 8.0)
                continue;
            if (!islands.isEmpty()) {
                if (inLeftTextCol[size_t(ci)])
                    continue;
                double minDist = 1e9;
                for (const QRect& isl : islands) {
                    const double dx = std::max(0.0, std::max(cl.rect.left() - double(isl.right() + 1),
                                                             double(isl.left()) - cl.rect.right()));
                    const double dy = std::max(0.0, std::max(cl.rect.top() - double(isl.bottom() + 1),
                                                             double(isl.top()) - cl.rect.bottom()));
                    minDist = std::min(minDist, std::hypot(dx, dy));
                }
                if (minDist > maxLabelDist)
                    continue;
            }
            const QRect ir = cl.rect.toAlignedRect().intersected(QRect(0, 0, W, H));
            if (ir.width() < 4 || ir.height() < 6)
                continue;
            constexpr int kPad = 8;
            QImage clean(ir.width() + 2 * kPad, ir.height() + 2 * kPad, QImage::Format_RGB32);
            clean.fill(Qt::white);
            std::vector<int> rV, gV, bV;
            for (int y = ir.top(); y <= ir.bottom(); ++y) {
                const int* lrow = labels.data() + size_t(y) * size_t(W);
                QRgb* dst = reinterpret_cast<QRgb*>(clean.scanLine(y - ir.top() + kPad));
                const QRgb* rgbRow = hasRgb ? reinterpret_cast<const QRgb*>(rgbWork.constScanLine(y)) : nullptr;
                for (int x = ir.left(); x <= ir.right(); ++x) {
                    const int lb = lrow[x];
                    if (lb > 0 && cl.ids.contains(lb)) {
                        dst[x - ir.left() + kPad] = qRgb(16, 16, 16);
                        if (rgbRow) {
                            const QRgb px = rgbRow[x];
                            rV.push_back(qRed(px));
                            gV.push_back(qGreen(px));
                            bV.push_back(qBlue(px));
                        }
                    }
                }
            }
            QColor semCol;
            if (rV.size() >= 6) {
                const size_t mid = rV.size() / 2;
                std::nth_element(rV.begin(), rV.begin() + mid, rV.end());
                std::nth_element(gV.begin(), gV.begin() + mid, gV.end());
                std::nth_element(bV.begin(), bV.begin() + mid, bV.end());
                QColor raw(rV[mid], gV[mid], bV[mid]);
                int h = 0, s = 0, v = 0;
                raw.getHsv(&h, &s, &v);
                if (s >= 48) {
                    if (darkCanvas) {
                        v = std::max(v, 220);
                        s = std::clamp(s, 110, 215);
                    } else {
                        v = std::min(v, 180);
                        s = std::max(s, 125);
                    }
                    semCol = QColor::fromHsv(h, s, v);
                }
            }
            outLabels->push_back({cl.rect,
                                  softenLabelCrop(clean, ir, kPad, rgbWork, labels, cl.ids,
                                                  [&](int lb) { return comps[size_t(lb)].keep; }, W, H),
                                  semCol});
        }
    }

    for (size_t i = 0; i < mask.size(); ++i) {
        const int lbl = labels[i];
        if (lbl == 0 || !comps[size_t(lbl)].keep)
            mask[i] = 0;
    }

    if (dMaxX < dMinX || dMaxY < dMinY)
        return {};
    return QRect(dMinX, dMinY, dMaxX - dMinX + 1, dMaxY - dMinY + 1);
}

// Esqueletización Zhang-Suen (reduce líneas a 1 px de grosor manteniendo topología)
void zhangSuenThinning(std::vector<uint8_t>& img, int W, int H, const QRect& roi) {
    if (roi.isEmpty())
        return;
    const int x0 = std::max(1, roi.left());
    const int y0 = std::max(1, roi.top());
    const int x1 = std::min(W - 2, roi.right());
    const int y1 = std::min(H - 2, roi.bottom());

    std::vector<int> toRemove;
    toRemove.reserve(4096);

    for (int iter = 0; iter < 60; ++iter) {
        bool changed = false;
        for (int step = 0; step < 2; ++step) {
            toRemove.clear();
            for (int y = y0; y <= y1; ++y) {
                const uint8_t* prev = img.data() + size_t(y - 1) * size_t(W);
                const uint8_t* curr = img.data() + size_t(y) * size_t(W);
                const uint8_t* next = img.data() + size_t(y + 1) * size_t(W);
                for (int x = x0; x <= x1; ++x) {
                    if (!curr[x])
                        continue;
                    const uint8_t p2 = prev[x];
                    const uint8_t p3 = prev[x + 1];
                    const uint8_t p4 = curr[x + 1];
                    const uint8_t p5 = next[x + 1];
                    const uint8_t p6 = next[x];
                    const uint8_t p7 = next[x - 1];
                    const uint8_t p8 = curr[x - 1];
                    const uint8_t p9 = prev[x - 1];

                    const int B = p2 + p3 + p4 + p5 + p6 + p7 + p8 + p9;
                    if (B < 2 || B > 6)
                        continue;

                    const int A = (p2 == 0 && p3 == 1) + (p3 == 0 && p4 == 1) +
                                  (p4 == 0 && p5 == 1) + (p5 == 0 && p6 == 1) +
                                  (p6 == 0 && p7 == 1) + (p7 == 0 && p8 == 1) +
                                  (p8 == 0 && p9 == 1) + (p9 == 0 && p2 == 1);
                    if (A != 1)
                        continue;

                    if (step == 0) {
                        if (p2 * p4 * p6 != 0 || p4 * p6 * p8 != 0)
                            continue;
                    } else {
                        if (p2 * p4 * p8 != 0 || p2 * p6 * p8 != 0)
                            continue;
                    }
                    toRemove.push_back(y * W + x);
                }
            }
            if (!toRemove.empty()) {
                changed = true;
                for (int idx : toRemove)
                    img[size_t(idx)] = 0;
            }
        }
        if (!changed)
            break;
    }

    // Limpieza de píxeles redundantes en esquinas en L (deja curvas de 1 px estricto sin falsas uniones)
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            if (!img[size_t(y * W + x)])
                continue;
            const uint8_t n = img[size_t((y - 1) * W + x)];
            const uint8_t s = img[size_t((y + 1) * W + x)];
            const uint8_t e = img[size_t(y * W + x + 1)];
            const uint8_t w = img[size_t(y * W + x - 1)];
            const uint8_t ne = img[size_t((y - 1) * W + x + 1)];
            const uint8_t nw = img[size_t((y - 1) * W + x - 1)];
            const uint8_t se = img[size_t((y + 1) * W + x + 1)];
            const uint8_t sw = img[size_t((y + 1) * W + x - 1)];
            if ((n && e && !sw && !s && !w) || (e && s && !nw && !n && !w) ||
                (s && w && !ne && !n && !e) || (w && n && !se && !s && !e)) {
                img[size_t(y * W + x)] = 0;
            }
        }
    }

    // Podar pequeños espolones de 1..4 px causados por antialiasing en bordes curvos
    static constexpr int dx8[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    static constexpr int dy8[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    for (int p = 0; p < 4; ++p) {
        toRemove.clear();
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                if (!img[size_t(y * W + x)])
                    continue;
                int deg = 0;
                for (int k = 0; k < 8; ++k)
                    deg += img[size_t((y + dy8[k]) * W + (x + dx8[k]))];
                if (deg == 1)
                    toRemove.push_back(y * W + x);
            }
        }
        if (toRemove.empty())
            break;
        for (int idx : toRemove)
            img[size_t(idx)] = 0;
    }
}

struct SkeletonChain {
    QVector<QPointF> points;
    bool closedLoop = false;
};

// Extrae cadenas ordenadas de píxeles entre extremos, uniones y lazos cerrados
QVector<SkeletonChain> extractSkeletonChains(const std::vector<uint8_t>& skel,
                                             int W,
                                             int H,
                                             const QRect& roi,
                                             int minLoopPts = 8) {
    QVector<SkeletonChain> chains;
    if (roi.isEmpty())
        return chains;

    static constexpr int dx8[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    static constexpr int dy8[8] = {0, 1, 1, 1, 0, -1, -1, -1};

    const int x0 = std::max(0, roi.left());
    const int y0 = std::max(0, roi.top());
    const int x1 = std::min(W - 1, roi.right());
    const int y1 = std::min(H - 1, roi.bottom());

    auto neighborsOf = [&](int x, int y, int outIdx[8]) -> int {
        int count = 0;
        for (int k = 0; k < 8; ++k) {
            const int nx = x + dx8[k];
            const int ny = y + dy8[k];
            if (nx >= 0 && nx < W && ny >= 0 && ny < H && skel[size_t(ny * W + nx)])
                outIdx[count++] = ny * W + nx;
        }
        return count;
    };

    // Clasificar nodos usando el Número de Cruces (Crossing Number) en el anillo de 8 vecinos:
    // CN == 1 -> extremo real; CN >= 3 -> unión real (evita falsas uniones en escaleras diagonales/círculos)
    auto crossingNumber = [&](int x, int y) -> int {
        uint8_t r[8];
        for (int k = 0; k < 8; ++k) {
            const int nx = x + dx8[k];
            const int ny = y + dy8[k];
            r[k] = (nx >= 0 && nx < W && ny >= 0 && ny < H && skel[size_t(ny * W + nx)]) ? 1 : 0;
        }
        int cn = 0;
        for (int k = 0; k < 8; ++k) {
            if (r[k] == 0 && r[(k + 1) % 8] == 1)
                ++cn;
        }
        return cn;
    };

    std::vector<uint8_t> isNode(size_t(W) * size_t(H), 0);
    std::vector<int> nodeId(size_t(W) * size_t(H), -1);
    QVector<QPointF> nodeCenters;

    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const int idx = y * W + x;
            if (!skel[size_t(idx)])
                continue;
            const int cn = crossingNumber(x, y);
            if (cn == 1 || cn >= 3)
                isNode[size_t(idx)] = (cn >= 3) ? 2 : 1;
        }
    }

    // Agrupar píxeles adyacentes de unión en un único nodo centroide
    std::queue<int> q;
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const int idx = y * W + x;
            if (isNode[size_t(idx)] == 0 || nodeId[size_t(idx)] >= 0)
                continue;
            const int nid = int(nodeCenters.size());
            double sx = 0.0, sy = 0.0;
            int cnt = 0;
            if (isNode[size_t(idx)] == 1) {
                nodeId[size_t(idx)] = nid;
                nodeCenters.push_back(QPointF(x, y));
                continue;
            }
            nodeId[size_t(idx)] = nid;
            q.push(idx);
            while (!q.empty()) {
                const int cur = q.front();
                q.pop();
                const int cx = cur % W;
                const int cy = cur / W;
                sx += cx;
                sy += cy;
                cnt++;
                for (int k = 0; k < 8; ++k) {
                    const int nx = cx + dx8[k];
                    const int ny = cy + dy8[k];
                    if (nx < 0 || nx >= W || ny < 0 || ny >= H)
                        continue;
                    const int nidx = ny * W + nx;
                    if (isNode[size_t(nidx)] == 2 && nodeId[size_t(nidx)] < 0) {
                        nodeId[size_t(nidx)] = nid;
                        q.push(nidx);
                    }
                }
            }
            nodeCenters.push_back(QPointF(sx / cnt, sy / cnt));
        }
    }

    std::vector<uint8_t> visitedEdge(size_t(W) * size_t(H), 0);

    // 1) Trazar ramas que salen desde cualquier nodo (extremo o unión)
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const int startIdx = y * W + x;
            if (nodeId[size_t(startIdx)] < 0)
                continue;
            const int startNode = nodeId[size_t(startIdx)];
            int nb[8];
            const int deg = neighborsOf(x, y, nb);
            for (int k = 0; k < deg; ++k) {
                const int nextIdx = nb[k];
                if (nodeId[size_t(nextIdx)] == startNode)
                    continue;
                if (nodeId[size_t(nextIdx)] >= 0) {
                    // Arista directa entre dos nodos distintos: solo emitir una vez
                    if (startNode < nodeId[size_t(nextIdx)]) {
                        SkeletonChain ch;
                        ch.points = {nodeCenters[startNode], nodeCenters[nodeId[size_t(nextIdx)]]};
                        chains.push_back(ch);
                    }
                    continue;
                }
                if (visitedEdge[size_t(nextIdx)])
                    continue;

                SkeletonChain ch;
                ch.points.push_back(nodeCenters[startNode]);
                int prev = startIdx;
                int cur = nextIdx;
                while (true) {
                    visitedEdge[size_t(cur)] = 1;
                    const int cx = cur % W;
                    const int cy = cur / W;
                    ch.points.push_back(QPointF(cx, cy));

                    int cnb[8];
                    const int cdeg = neighborsOf(cx, cy, cnb);
                    int nextStep = -1;
                    int hitNode = -1;
                    for (int m = 0; m < cdeg; ++m) {
                        const int cand = cnb[m];
                        if (cand == prev)
                            continue;
                        if (nodeId[size_t(cand)] >= 0) {
                            if (nodeId[size_t(cand)] != startNode || ch.points.size() > 6) {
                                hitNode = nodeId[size_t(cand)];
                                break;
                            }
                            continue;
                        }
                        if (!visitedEdge[size_t(cand)]) {
                            nextStep = cand;
                            break;
                        }
                    }
                    if (hitNode >= 0) {
                        ch.points.push_back(nodeCenters[hitNode]);
                        ch.closedLoop = (hitNode == startNode && ch.points.size() > 8);
                        break;
                    }
                    if (nextStep < 0)
                        break;
                    prev = cur;
                    cur = nextStep;
                }
                if (ch.points.size() >= 3)
                    chains.push_back(ch);
            }
        }
    }

    // 2) Trazar lazos cerrados puros (sin nodos de grado != 2, ej. círculo o triángulo aislado)
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const int startIdx = y * W + x;
            if (!skel[size_t(startIdx)] || nodeId[size_t(startIdx)] >= 0 || visitedEdge[size_t(startIdx)])
                continue;

            SkeletonChain ch;
            ch.closedLoop = true;
            int prev = -1;
            int cur = startIdx;
            while (true) {
                visitedEdge[size_t(cur)] = 1;
                const int cx = cur % W;
                const int cy = cur / W;
                ch.points.push_back(QPointF(cx, cy));
                int cnb[8];
                const int cdeg = neighborsOf(cx, cy, cnb);
                int nextStep = -1;
                for (int m = 0; m < cdeg; ++m) {
                    const int cand = cnb[m];
                    if (cand == prev)
                        continue;
                    if (!visitedEdge[size_t(cand)] && nodeId[size_t(cand)] < 0) {
                        nextStep = cand;
                        break;
                    }
                }
                if (nextStep < 0)
                    break;
                prev = cur;
                cur = nextStep;
            }
            if (ch.points.size() >= minLoopPts)
                chains.push_back(ch);
        }
    }

    return chains;
}

struct CircleFit {
    bool valid = false;
    QPointF center;
    double radius = 0.0;
    double rmsError = 0.0;
    double maxError = 0.0;
    double spanRad = 0.0;
};

// Ajuste algebraico de círculo (Kåsa)
CircleFit fitCircleKasa(const QVector<QPointF>& pts, bool closedLoop) {
    CircleFit res;
    if (pts.size() < 8)
        return res;

    double mx = 0.0, my = 0.0;
    for (const QPointF& p : pts) {
        mx += p.x();
        my += p.y();
    }
    mx /= double(pts.size());
    my /= double(pts.size());

    double Suu = 0.0, Suv = 0.0, Svv = 0.0, Suuu = 0.0, Svvv = 0.0, Suvv = 0.0, Svuu = 0.0;
    for (const QPointF& p : pts) {
        const double u = p.x() - mx;
        const double v = p.y() - my;
        const double uu = u * u;
        const double vv = v * v;
        Suu += uu;
        Suv += u * v;
        Svv += vv;
        Suuu += uu * u;
        Svvv += vv * v;
        Suvv += u * vv;
        Svuu += v * uu;
    }

    const double det = Suu * Svv - Suv * Suv;
    if (std::abs(det) < 1e-6)
        return res;

    const double rhs1 = 0.5 * (Suuu + Suvv);
    const double rhs2 = 0.5 * (Svvv + Svuu);
    const double uc = (rhs1 * Svv - rhs2 * Suv) / det;
    const double vc = (Suu * rhs2 - Suv * rhs1) / det;
    const double R = std::sqrt(uc * uc + vc * vc + (Suu + Svv) / double(pts.size()));
    if (!std::isfinite(R) || R < 14.0)
        return res;

    const QPointF center(mx + uc, my + vc);
    double sumSq = 0.0;
    double maxErr = 0.0;
    double totalAngle = 0.0;
    for (int i = 0; i < pts.size(); ++i) {
        const double err = std::abs(ptDist(pts[i], center) - R);
        sumSq += err * err;
        maxErr = std::max(maxErr, err);
        if (i > 0) {
            const double a0 = std::atan2(pts[i - 1].y() - center.y(), pts[i - 1].x() - center.x());
            const double a1 = std::atan2(pts[i].y() - center.y(), pts[i].x() - center.x());
            double da = a1 - a0;
            while (da > std::numbers::pi)
                da -= 2.0 * std::numbers::pi;
            while (da < -std::numbers::pi)
                da += 2.0 * std::numbers::pi;
            totalAngle += da;
        }
    }

    res.valid = true;
    res.center = center;
    res.radius = R;
    res.rmsError = std::sqrt(sumSq / double(pts.size()));
    res.maxError = maxErr;
    res.spanRad = closedLoop ? (2.0 * std::numbers::pi) : std::abs(totalAngle);
    return res;
}

void douglasPeuckerRec(const QVector<QPointF>& pts, int start, int end, double eps, QVector<QPointF>& out) {
    if (end <= start + 1)
        return;
    double maxDist = -1.0;
    int splitIdx = -1;
    for (int i = start + 1; i < end; ++i) {
        const double d = ptToSegDist(pts[i], pts[start], pts[end]);
        if (d > maxDist) {
            maxDist = d;
            splitIdx = i;
        }
    }
    if (maxDist > eps && splitIdx > start && splitIdx < end) {
        douglasPeuckerRec(pts, start, splitIdx, eps, out);
        out.push_back(pts[splitIdx]);
        douglasPeuckerRec(pts, splitIdx, end, eps, out);
    }
}

QVector<QPointF> simplifyPolyline(const QVector<QPointF>& pts, double eps, bool closedLoop) {
    if (pts.size() <= 2)
        return pts;
    if (!closedLoop) {
        QVector<QPointF> out;
        out.push_back(pts.first());
        douglasPeuckerRec(pts, 0, pts.size() - 1, eps, out);
        out.push_back(pts.last());
        return out;
    }

    // Para lazos cerrados, dividir por el par más lejano para evitar vértices artificiales
    int idxA = 0;
    int idxB = pts.size() / 2;
    double bestD = -1.0;
    const int step = std::max<int>(1, pts.size() / 48);
    for (int i = 0; i < pts.size(); i += step) {
        for (int j = i + step; j < pts.size(); j += step) {
            const double d = ptDist(pts[i], pts[j]);
            if (d > bestD) {
                bestD = d;
                idxA = i;
                idxB = j;
            }
        }
    }

    QVector<QPointF> half1, half2;
    for (int i = idxA; i <= idxB; ++i)
        half1.push_back(pts[i]);
    for (int i = idxB; i < pts.size(); ++i)
        half2.push_back(pts[i]);
    for (int i = 0; i <= idxA; ++i)
        half2.push_back(pts[i]);

    QVector<QPointF> s1 = simplifyPolyline(half1, eps, false);
    QVector<QPointF> s2 = simplifyPolyline(half2, eps, false);
    if (!s1.isEmpty())
        s1.pop_back();
    if (!s2.isEmpty())
        s2.pop_back();
    QVector<QPointF> ring = s1 + s2;
    return ring;
}

double angleBetweenDirs(const QPointF& d1, const QPointF& d2) {
    const double l1 = std::hypot(d1.x(), d1.y());
    const double l2 = std::hypot(d2.x(), d2.y());
    if (l1 < 1e-6 || l2 < 1e-6)
        return 0.0;
    const double c = std::clamp((d1.x() * d2.x() + d1.y() * d2.y()) / (l1 * l2), -1.0, 1.0);
    return std::acos(c);
}

// Poda ramas cortas muertas (<= 8 px) provocadas por letras o anotaciones que rozan una arista/vértice.
void pruneSkeletonSpurs(std::vector<uint8_t>& skel, int W, int H, const QRect& roi) {
    if (roi.isEmpty())
        return;
    static constexpr int dx8[8] = {-1, 0, 1, 1, 1, 0, -1, -1};
    static constexpr int dy8[8] = {-1, -1, -1, 0, 1, 1, 1, 0};
    auto countNeighbors = [&](int x, int y) {
        int deg = 0;
        for (int k = 0; k < 8; ++k) {
            const int nx = x + dx8[k];
            const int ny = y + dy8[k];
            if (nx >= 0 && nx < W && ny >= 0 && ny < H && skel[size_t(ny * W + nx)])
                ++deg;
        }
        return deg;
    };
    const int x0 = std::max(1, roi.left());
    const int y0 = std::max(1, roi.top());
    const int x1 = std::min(W - 2, roi.right());
    const int y1 = std::min(H - 2, roi.bottom());

    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            if (!skel[size_t(y * W + x)] || countNeighbors(x, y) != 1)
                continue;
            QVector<int> branch;
            int cx = x, cy = y;
            int prevIdx = -1;
            bool hitsJunction = false;
            for (int step = 0; step < 9; ++step) {
                const int curIdx = cy * W + cx;
                branch.push_back(curIdx);
                int nextIdx = -1;
                int deg = 0;
                for (int k = 0; k < 8; ++k) {
                    const int nx = cx + dx8[k];
                    const int ny = cy + dy8[k];
                    if (nx < 0 || nx >= W || ny < 0 || ny >= H)
                        continue;
                    const int nidx = ny * W + nx;
                    if (skel[size_t(nidx)]) {
                        ++deg;
                        if (nidx != prevIdx)
                            nextIdx = nidx;
                    }
                }
                if (deg >= 3) {
                    hitsJunction = true;
                    branch.pop_back(); // Conservar el píxel de la unión
                    break;
                }
                if (nextIdx < 0 || (step > 0 && deg == 1))
                    break;
                prevIdx = curIdx;
                cx = nextIdx % W;
                cy = nextIdx / W;
            }
            if (hitsJunction && branch.size() <= 8) {
                for (int idx : branch)
                    skel[size_t(idx)] = 0;
            }
        }
    }
}

// Extiende cada segmento recto siguiendo la tinta real de la máscara binaria original
// (corrige de forma 100% general cortes en uniones gruesas, bolitas o cuadraditos de 90°
// sin depender de heurísticas para figuras concretas).
void extendSegmentsAlongInk(QVector<Seg2D>& segs,
                            const std::vector<uint8_t>& inkMask,
                            const std::vector<uint8_t>& shadedCoreMask,
                            int W,
                            int H) {
    auto hasInkNear = [&](const QPointF& pt, const QPointF& perp) -> bool {
        for (int off = -2; off <= 2; ++off) {
            const int x = qRound(pt.x() + perp.x() * off);
            const int y = qRound(pt.y() + perp.y() * off);
            if (x >= 0 && x < W && y >= 0 && y < H && inkMask[size_t(y * W + x)])
                return true;
        }
        return false;
    };

    for (Seg2D& s : segs) {
        if (s.pattern != LinePattern::Solid)
            continue;
        const double len = ptDist(s.a, s.b);
        if (len < 16.0)
            continue;
        const QPointF u = (s.b - s.a) / len;
        const QPointF perp(-u.y(), u.x());
        const int maxSteps = int(std::clamp(len * 1.15, 24.0, 150.0));

        auto marchEnd = [&](QPointF& endpoint, const QPointF& dir) {
            QPointF lastInk = endpoint;
            int misses = 0;
            int coreSteps = 0;
            for (int step = 1; step <= maxSteps; ++step) {
                const QPointF cand = endpoint + dir * double(step);
                const int cx = qRound(cand.x());
                const int cy = qRound(cand.y());
                if (cx < 0 || cx >= W || cy < 0 || cy >= H)
                    break;
                if (!shadedCoreMask.empty() && shadedCoreMask[size_t(cy * W + cx)]) {
                    ++coreSteps;
                    if (coreSteps >= 2)
                        break;
                }
                if (hasInkNear(cand, perp)) {
                    lastInk = cand;
                    misses = 0;
                } else {
                    ++misses;
                    if (misses > 3)
                        break;
                }
            }
            endpoint = lastInk;
        };

        marchEnd(s.a, -u);
        marchEnd(s.b, u);
    }
}

// Detecta marcas reales de ángulo recto (cuadradito 90° hueco □ o sólido relleno ■)
// consultando la tinta original en cada esquina, T-junction o cruce de ~90° entre dos aristas.
QVector<std::array<QPointF, 3>> detectRightAngleMarks(const QVector<Seg2D>& segs,
                                                      const std::vector<uint8_t>& inkMask,
                                                      int W,
                                                      int H,
                                                      QVector<double>* outSquareSides = nullptr) {
    QVector<std::array<QPointF, 3>> marks;
    if (outSquareSides)
        outSquareSides->clear();
    if (segs.size() < 2)
        return marks;

    auto inkExact = [&](const QPointF& pt) -> bool {
        const int x = qRound(pt.x());
        const int y = qRound(pt.y());
        return x >= 0 && x < W && y >= 0 && y < H && inkMask[size_t(y * W + x)] != 0;
    };

    auto inkAt = [&](const QPointF& pt) -> bool {
        const int cx = qRound(pt.x());
        const int cy = qRound(pt.y());
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const int x = cx + dx;
                const int y = cy + dy;
                if (x >= 0 && x < W && y >= 0 && y < H && inkMask[size_t(y * W + x)])
                    return true;
            }
        }
        return false;
    };

    auto lineSupport = [&](const QPointF& a, const QPointF& b) -> double {
        constexpr int kSamples = 7;
        int hits = 0;
        for (int k = 1; k <= kSamples; ++k) {
            const double t = double(k) / double(kSamples + 1);
            if (inkAt(a + (b - a) * t))
                ++hits;
        }
        return double(hits) / double(kSamples);
    };

    // Recopilar vértices candidatos (extremos, T-junctions y cruces) con rayos salientes >= 20 px
    struct CornerRay {
        QPointF dir;
        double len = 0.0;
    };
    QVector<QPointF> vertices;
    auto addVertex = [&](const QPointF& p) {
        for (const QPointF& v : vertices) {
            if (ptDist(v, p) < 4.0)
                return;
        }
        vertices.push_back(p);
    };
    for (const Seg2D& s : segs) {
        addVertex(s.a);
        addVertex(s.b);
    }
    for (int i = 0; i < segs.size(); ++i) {
        for (int j = i + 1; j < segs.size(); ++j) {
            const QPointF r = segs[i].b - segs[i].a;
            const QPointF q = segs[j].b - segs[j].a;
            const double den = r.x() * q.y() - r.y() * q.x();
            if (std::abs(den) < 1e-9)
                continue;
            const QPointF w = segs[j].a - segs[i].a;
            const double t = (w.x() * q.y() - w.y() * q.x()) / den;
            const double u = (w.x() * r.y() - w.y() * r.x()) / den;
            if (t > -0.02 && t < 1.02 && u > -0.02 && u < 1.02)
                addVertex(segs[i].a + r * t);
        }
    }

    constexpr double kHalfPi = std::numbers::pi * 0.5;
    constexpr double kRightTol = 15.0 * std::numbers::pi / 180.0;
    constexpr double kSolidRightTol = 10.0 * std::numbers::pi / 180.0;

    for (const QPointF& v : vertices) {
        QVector<CornerRay> rays;
        for (const Seg2D& s : segs) {
            const double dA = ptDist(v, s.a);
            const double dB = ptDist(v, s.b);
            if (dA < 4.5 && ptDist(s.a, s.b) >= 22.0) {
                const QPointF d = s.b - v;
                const double l = std::hypot(d.x(), d.y());
                if (l >= 20.0)
                    rays.push_back({d / l, l});
            } else if (dB < 4.5 && ptDist(s.a, s.b) >= 22.0) {
                const QPointF d = s.a - v;
                const double l = std::hypot(d.x(), d.y());
                if (l >= 20.0)
                    rays.push_back({d / l, l});
            } else {
                // T-junction: v cae en el interior de s -> aporta dos rayos opuestos
                double t = 0.0;
                if (ptToSegDist(v, s.a, s.b, &t) < 4.5 && t > 0.05 && t < 0.95) {
                    const QPointF d1 = s.a - v;
                    const QPointF d2 = s.b - v;
                    const double l1 = std::hypot(d1.x(), d1.y());
                    const double l2 = std::hypot(d2.x(), d2.y());
                    if (l1 >= 20.0)
                        rays.push_back({d1 / l1, l1});
                    if (l2 >= 20.0)
                        rays.push_back({d2 / l2, l2});
                }
            }
        }

        double bestVertScore = 0.0;
        double bestVertSide = 0.0;
        std::array<QPointF, 3> bestVertMark{};
        bool hasBestVertMark = false;
        for (int i = 0; i < rays.size(); ++i) {
            for (int j = i + 1; j < rays.size(); ++j) {
                const double ang = angleBetweenDirs(rays[i].dir, rays[j].dir);
                if (std::abs(ang - kHalfPi) > kRightTol)
                    continue;

                const double maxD = std::min({22.0, rays[i].len * 0.40, rays[j].len * 0.40});
                double bestScore = 0.0;
                double bestD = 0.0;
                // 1) Cuadradito hueco □
                for (double d = 8.0; d <= maxD; d += 2.0) {
                    const QPointF p1 = v + rays[i].dir * d;
                    const QPointF p2 = v + rays[j].dir * d;
                    const QPointF corner = v + (rays[i].dir + rays[j].dir) * d;
                    if (!inkAt(corner))
                        continue;
                    // Comprobar 4 puntos interiores para descartar manchas sólidas y arcos curvos
                    // (un arco curvo pasa por (0.71, 0.71), mientras que un □ hueco está vacío ahí).
                    const double offsets[4][2] = {{0.30, 0.30}, {0.65, 0.30}, {0.30, 0.65}, {0.70, 0.70}};
                    int interiorInk = 0;
                    for (const auto& o : offsets) {
                        const QPointF ip = v + rays[i].dir * (o[0] * d) + rays[j].dir * (o[1] * d);
                        if (inkExact(ip))
                            ++interiorInk;
                    }
                    if (interiorInk >= 2)
                        continue;
                    const double s1 = lineSupport(p1, corner);
                    const double s2 = lineSupport(p2, corner);
                    if (s1 >= 0.78 && s2 >= 0.78) {
                        const double score = s1 + s2;
                        if (score > bestScore) {
                            bestScore = score;
                            bestD = d;
                        }
                    }
                }

                // 2) Cuadradito sólido relleno ■ (esquina 80°..100°, relleno >= 65% y anillo exterior < 25%)
                if (bestD <= 0.0 && std::abs(ang - kHalfPi) <= kSolidRightTol) {
                    const double maxSolid = std::min({24.0, rays[i].len * 0.45, rays[j].len * 0.45});
                    for (double s = maxSolid; s >= 6.0; s -= 1.5) {
                        int inHits = 0;
                        constexpr int kGrid = 5;
                        for (int gy = 0; gy < kGrid; ++gy) {
                            const double fy = 0.15 + 0.70 * double(gy) / double(kGrid - 1);
                            for (int gx = 0; gx < kGrid; ++gx) {
                                const double fx = 0.15 + 0.70 * double(gx) / double(kGrid - 1);
                                const QPointF ip = v + rays[i].dir * (fx * s) + rays[j].dir * (fy * s);
                                if (inkExact(ip))
                                    ++inHits;
                            }
                        }
                        const double fillFrac = double(inHits) / double(kGrid * kGrid);
                        if (fillFrac < 0.65)
                            continue;

                        static constexpr double outerPts[15][2] = {
                            {0.35, 1.35}, {0.65, 1.35}, {0.95, 1.35},
                            {0.35, 1.65}, {0.65, 1.65}, {0.95, 1.65},
                            {1.35, 0.35}, {1.35, 0.65}, {1.35, 0.95},
                            {1.65, 0.35}, {1.65, 0.65}, {1.65, 0.95},
                            {1.35, 1.35}, {1.60, 1.60}, {1.85, 1.85}
                        };
                        int outHits = 0;
                        int outTotal = 0;
                        for (const auto& op : outerPts) {
                            const QPointF pt = v + rays[i].dir * (op[0] * s) + rays[j].dir * (op[1] * s);
                            const int px = qRound(pt.x());
                            const int py = qRound(pt.y());
                            if (px >= 0 && px < W && py >= 0 && py < H) {
                                ++outTotal;
                                if (inkMask[size_t(py * W + px)])
                                    ++outHits;
                            }
                        }
                        if (outTotal >= 6 && double(outHits) / double(outTotal) < 0.25) {
                            bestScore = 1.6 + fillFrac * 0.4;
                            bestD = s;
                            break;
                        }
                    }
                }

                if (bestD > 0.0 && bestScore > bestVertScore) {
                    // Usar los extremos reales de los brazos (igual que ShapeKind::RightAngle al dibujarlo en Finily),
                    // para que shapePath calcule el tamaño estándar (hasta 22 px) y attachNewShape lo enlace a las aristas.
                    const QPointF arm1 = v + rays[i].dir * rays[i].len;
                    const QPointF arm2 = v + rays[j].dir * rays[j].len;
                    bestVertScore = bestScore;
                    bestVertSide = bestD;
                    bestVertMark = {arm1, v, arm2};
                    hasBestVertMark = true;
                }
            }
        }
        if (hasBestVertMark) {
            marks.push_back(bestVertMark);
            if (outSquareSides)
                outSquareSides->push_back(bestVertSide);
        }
    }
    return marks;
}

// Calcula el ángulo de inclinación residual (en radianes) de una foto chueca
// exigiendo consenso sólido (>= 3 segmentos largos concordantes dentro de ±1.2° de la mediana)
// para jamás rotar capturas digitales limpias con secantes intencionalmente inclinadas.
double estimateDeskewAngleRad(const QVector<Seg2D>& segs) {
    constexpr double kCandMaxRad = 8.5 * std::numbers::pi / 180.0;
    constexpr double kMinTiltRad = 0.8 * std::numbers::pi / 180.0;
    constexpr double kMaxTiltRad = 6.5 * std::numbers::pi / 180.0;
    constexpr double kAgreeRad = 1.2 * std::numbers::pi / 180.0;
    constexpr double kHalfPi = std::numbers::pi * 0.5;

    struct SkewCand {
        double err = 0.0;
        double len = 0.0;
    };
    QVector<SkewCand> cands;
    for (const Seg2D& s : segs) {
        const double len = ptDist(s.a, s.b);
        if (len < 45.0)
            continue;
        const double ang = std::atan2(s.b.y() - s.a.y(), s.b.x() - s.a.x());
        const double nearestAxis = std::round(ang / kHalfPi) * kHalfPi;
        const double err = ang - nearestAxis;
        if (std::abs(err) <= kCandMaxRad)
            cands.push_back({err, len});
    }
    if (cands.size() < 2)
        return 0.0;

    std::vector<double> errs;
    errs.reserve(size_t(cands.size()));
    for (const SkewCand& c : cands)
        errs.push_back(c.err);
    std::sort(errs.begin(), errs.end());
    const double medianSkew = errs[errs.size() / 2];
    if (std::abs(medianSkew) < kMinTiltRad || std::abs(medianSkew) > kMaxTiltRad)
        return 0.0;

    int inliers = 0;
    double weightedSum = 0.0;
    double totalWeight = 0.0;
    for (const SkewCand& c : cands) {
        if (std::abs(c.err - medianSkew) <= kAgreeRad) {
            ++inliers;
            weightedSum += c.err * c.len;
            totalWeight += c.len;
        }
    }
    if (inliers < 2 || inliers * 2 < cands.size() || totalWeight < 110.0)
        return 0.0;

    const double skew = weightedSum / totalWeight;
    return (std::abs(skew) >= kMinTiltRad && std::abs(skew) <= kMaxTiltRad) ? skew : 0.0;
}

QPointF rotatePointAround(const QPointF& pt, const QPointF& pivot, double cosA, double sinA) {
    const double dx = pt.x() - pivot.x();
    const double dy = pt.y() - pivot.y();
    return QPointF(pivot.x() + dx * cosA - dy * sinA, pivot.y() + dx * sinA + dy * cosA);
}

// Regularización ortogonal suave (±3.5°): nivela a 0.0° y 90.0° exactos únicamente
// las aristas que ya son casi horizontales o verticales (corrige cizalladura/perspectiva
// de fotos de libros sin tocar cevianas ni lados inclinados), manteniendo vértices compartidos.
void regularizeNearOrthogonalSegments(QVector<Seg2D>& segs) {
    if (segs.isEmpty())
        return;
    constexpr double kMaxOrthoRad = 3.5 * std::numbers::pi / 180.0;

    // Construir lista de vértices únicos compartidos
    QVector<QPointF> verts;
    auto vertIdx = [&](const QPointF& p) -> int {
        for (int i = 0; i < verts.size(); ++i) {
            if (ptDist(verts[i], p) < 2.5)
                return i;
        }
        verts.push_back(p);
        return int(verts.size()) - 1;
    };
    QVector<QPair<int, int>> edges;
    edges.reserve(segs.size());
    for (const Seg2D& s : segs)
        edges.push_back({vertIdx(s.a), vertIdx(s.b)});

    // Iterar 4 pasadas de relajación de restricciones H/V (converge exactamente en vértices compartidos)
    for (int iter = 0; iter < 4; ++iter) {
        for (const auto& e : edges) {
            const QPointF a = verts[e.first];
            const QPointF b = verts[e.second];
            const double dx = b.x() - a.x();
            const double dy = b.y() - a.y();
            const double len = std::hypot(dx, dy);
            if (len < 18.0)
                continue;
            const double angH = std::atan2(std::abs(dy), std::abs(dx));
            if (angH <= kMaxOrthoRad) {
                const double avgY = 0.5 * (a.y() + b.y());
                verts[e.first].setY(avgY);
                verts[e.second].setY(avgY);
            } else if (std::abs(angH - std::numbers::pi * 0.5) <= kMaxOrthoRad) {
                const double avgX = 0.5 * (a.x() + b.x());
                verts[e.first].setX(avgX);
                verts[e.second].setX(avgX);
            }
        }
    }

    for (int i = 0; i < segs.size(); ++i) {
        segs[i].a = verts[edges[i].first];
        segs[i].b = verts[edges[i].second];
    }
}

// Agrupa vértices cercanos, elimina duplicados, poda colitas/anotaciones, fusiona colineales y ajusta T-junctions
void cleanAndSnapSegments(QVector<Seg2D>& segs,
                          double snapRadius,
                          double diagramDiag,
                          const std::vector<uint8_t>& rawInkMask,
                          int W,
                          int H) {
    // 1) Agrupar extremos cercanos a centroides compartidos
    QVector<QPointF> clusters;
    QVector<int> clusterCounts;
    auto assignCluster = [&](QPointF& p) {
        double bestD = snapRadius;
        int bestIdx = -1;
        for (int i = 0; i < clusters.size(); ++i) {
            const double d = ptDist(p, clusters[i]);
            if (d <= bestD) {
                bestD = d;
                bestIdx = i;
            }
        }
        if (bestIdx >= 0) {
            const int n = clusterCounts[bestIdx];
            clusters[bestIdx] = QPointF((clusters[bestIdx].x() * n + p.x()) / (n + 1),
                                        (clusters[bestIdx].y() * n + p.y()) / (n + 1));
            clusterCounts[bestIdx] = n + 1;
        } else {
            clusters.push_back(p);
            clusterCounts.push_back(1);
        }
    };
    for (Seg2D& s : segs) {
        assignCluster(s.a);
        assignCluster(s.b);
    }
    auto snapToCluster = [&](QPointF& p) {
        double bestD = snapRadius * 1.25;
        int bestIdx = -1;
        for (int i = 0; i < clusters.size(); ++i) {
            const double d = ptDist(p, clusters[i]);
            if (d <= bestD) {
                bestD = d;
                bestIdx = i;
            }
        }
        if (bestIdx >= 0)
            p = clusters[bestIdx];
    };
    for (Seg2D& s : segs) {
        snapToCluster(s.a);
        snapToCluster(s.b);
    }

    // 2) T-junction snapping: extremos que casi tocan el interior de otro segmento
    const double tSnap = std::max(6.0, snapRadius * 0.9);
    for (int i = 0; i < segs.size(); ++i) {
        for (int endIdx = 0; endIdx < 2; ++endIdx) {
            QPointF& p = (endIdx == 0) ? segs[i].a : segs[i].b;
            for (int j = 0; j < segs.size(); ++j) {
                if (i == j)
                    continue;
                double t = 0.0;
                const double d = ptToSegDist(p, segs[j].a, segs[j].b, &t);
                if (d <= tSnap && t > 0.04 && t < 0.96) {
                    p = segs[j].a + (segs[j].b - segs[j].a) * t;
                    break;
                }
            }
        }
    }

    // 3) Eliminar segmentos muy cortos o duplicados
    auto prune = [&]() {
        QVector<Seg2D> out;
        for (const Seg2D& s : segs) {
            if (ptDist(s.a, s.b) < 8.0)
                continue;
            bool dup = false;
            for (const Seg2D& o : out) {
                if (o.pattern == s.pattern
                    && ((ptDist(s.a, o.a) < 2.5 && ptDist(s.b, o.b) < 2.5) ||
                        (ptDist(s.a, o.b) < 2.5 && ptDist(s.b, o.a) < 2.5))) {
                    dup = true;
                    break;
                }
            }
            if (!dup)
                out.push_back(s);
        }
        segs = out;
    };
    prune();

    auto degreeAt = [&](const QPointF& p) -> int {
        int deg = 0;
        for (const Seg2D& s : segs) {
            if (ptDist(s.a, p) < 3.0 || ptDist(s.b, p) < 3.0)
                ++deg;
        }
        return deg;
    };

    // 4) Podar colitas sueltas (letras que tocaban un vértice, ej. "C") y flechas flotantes aisladas
    const double maxSpurLen = std::max(22.0, diagramDiag * 0.068);
    const double maxFloatingLen = std::max(40.0, diagramDiag * 0.28);
    auto pruneDanglingSpurs = [&]() -> bool {
        bool removedAny = false;
        bool loop = true;
        constexpr double kCollinearTailTol = 18.0 * std::numbers::pi / 180.0;
        while (loop) {
            loop = false;
            for (int i = segs.size() - 1; i >= 0; --i) {
                const double len = ptDist(segs[i].a, segs[i].b);
                const int da = degreeAt(segs[i].a);
                const int db = degreeAt(segs[i].b);
                if (((da == 1 && db >= 2) || (db == 1 && da >= 2)) && len < maxSpurLen) {
                    const QPointF shared = (da >= 2) ? segs[i].a : segs[i].b;
                    const QPointF freePt = (da >= 2) ? segs[i].b : segs[i].a;
                    bool isCollinearRayTail = false;
                    for (int j = 0; j < segs.size(); ++j) {
                        if (j == i)
                            continue;
                        QPointF otherPt;
                        if (ptDist(segs[j].a, shared) < 3.0)
                            otherPt = segs[j].b;
                        else if (ptDist(segs[j].b, shared) < 3.0)
                            otherPt = segs[j].a;
                        else
                            continue;
                        if (ptDist(shared, otherPt) >= 24.0 &&
                            angleBetweenDirs(freePt - shared, shared - otherPt) <= kCollinearTailTol) {
                            isCollinearRayTail = true;
                            break;
                        }
                    }
                    if (isCollinearRayTail)
                        continue;
                    segs.removeAt(i);
                    removedAny = true;
                    loop = true;
                }
            }
        }
        return removedAny;
    };
    bool prunedSpur = true;
    while (prunedSpur) {
        prunedSpur = pruneDanglingSpurs();
        for (int i = segs.size() - 1; i >= 0; --i) {
            const double len = ptDist(segs[i].a, segs[i].b);
            const int da = degreeAt(segs[i].a);
            const int db = degreeAt(segs[i].b);
            // Flecha o línea de anotación completamente desconectada y corta (respetar punteadas)
            if (segs[i].pattern == LinePattern::Solid && da == 1 && db == 1 && segs.size() >= 3 && len < maxFloatingLen) {
                segs.removeAt(i);
                prunedSpur = true;
            }
        }
    }

    // 5) Fusionar segmentos colineales (incluso corrigiendo pequeños bultos por puntos de lápiz sobre una arista)
    constexpr double kMaxCollinearRad = 12.0 * std::numbers::pi / 180.0;
    const double maxBumpOffset = std::max(6.5, diagramDiag * 0.022);
    bool merged = true;
    while (merged) {
        merged = false;
        for (int i = 0; i < segs.size() && !merged; ++i) {
            for (int j = i + 1; j < segs.size() && !merged; ++j) {
                if (segs[i].pattern != segs[j].pattern)
                    continue;
                QPointF shared, otherI, otherJ;
                bool share = false;
                if (ptDist(segs[i].a, segs[j].a) < 2.5) {
                    shared = segs[i].a; otherI = segs[i].b; otherJ = segs[j].b; share = true;
                } else if (ptDist(segs[i].a, segs[j].b) < 2.5) {
                    shared = segs[i].a; otherI = segs[i].b; otherJ = segs[j].a; share = true;
                } else if (ptDist(segs[i].b, segs[j].a) < 2.5) {
                    shared = segs[i].b; otherI = segs[i].a; otherJ = segs[j].b; share = true;
                } else if (ptDist(segs[i].b, segs[j].b) < 2.5) {
                    shared = segs[i].b; otherI = segs[i].a; otherJ = segs[j].a; share = true;
                }
                if (!share)
                    continue;

                if (degreeAt(shared) != 2)
                    continue;

                const QPointF dir1 = shared - otherI;
                const QPointF dir2 = otherJ - shared;
                const double devFromLine = ptToSegDist(shared, otherI, otherJ);
                const bool isCollinear = angleBetweenDirs(dir1, dir2) <= kMaxCollinearRad;
                const bool isSmallBump = (std::min(ptDist(otherI, shared), ptDist(shared, otherJ)) < 26.0 &&
                                          devFromLine <= maxBumpOffset);
                if (isCollinear || isSmallBump) {
                    segs[i] = Seg2D{otherI, otherJ, segs[i].pattern, segs[i].ending, segs[i].color};
                    segs.removeAt(j);
                    merged = true;
                }
            }
        }
    }

    // 5b) Puenteo de huecos colineales (cierra cortes provocados por puntos/marcas sobre una arista como AC)
    constexpr double kGapAngleRad = 9.5 * std::numbers::pi / 180.0;
    const double maxGapDist = std::max(28.0, diagramDiag * 0.095);
    bool bridged = true;
    while (bridged) {
        bridged = false;
        for (int i = 0; i < segs.size() && !bridged; ++i) {
            for (int j = i + 1; j < segs.size() && !bridged; ++j) {
                if (segs[i].pattern != segs[j].pattern)
                    continue;
                const QPointF di = segs[i].b - segs[i].a;
                const QPointF dj = segs[j].b - segs[j].a;
                const double ang = angleBetweenDirs(di, dj);
                if (ang > kGapAngleRad && std::abs(ang - std::numbers::pi) > kGapAngleRad)
                    continue;

                // Encontrar el par de extremos más cercano entre segs[i] y segs[j]
                struct PairCand { QPointF cI, fI, cJ, fJ; double d; };
                const PairCand cands[4] = {
                    {segs[i].a, segs[i].b, segs[j].a, segs[j].b, ptDist(segs[i].a, segs[j].a)},
                    {segs[i].a, segs[i].b, segs[j].b, segs[j].a, ptDist(segs[i].a, segs[j].b)},
                    {segs[i].b, segs[i].a, segs[j].a, segs[j].b, ptDist(segs[i].b, segs[j].a)},
                    {segs[i].b, segs[i].a, segs[j].b, segs[j].a, ptDist(segs[i].b, segs[j].b)},
                };
                int best = 0;
                for (int k = 1; k < 4; ++k) {
                    if (cands[k].d < cands[best].d)
                        best = k;
                }
                const PairCand& bc = cands[best];
                if (bc.d <= 2.5 || bc.d > maxGapDist)
                    continue;

                // Ambos extremos cercanos deben estar alineados sobre la recta farI—farJ y en orden
                double tI = 0.0, tJ = 0.0;
                const double offI = ptToSegDist(bc.cI, bc.fI, bc.fJ, &tI);
                const double offJ = ptToSegDist(bc.cJ, bc.fI, bc.fJ, &tJ);
                if (offI > 5.5 || offJ > 5.5 || !(tI > 0.02 && tI < tJ && tJ < 0.98))
                    continue;

                const int degI = degreeAt(bc.cI);
                const int degJ = degreeAt(bc.cJ);
                if (degI == 1 && degJ == 1) {
                    segs[i] = Seg2D{bc.fI, bc.fJ, segs[i].pattern, segs[i].ending, segs[i].color};
                    segs.removeAt(j);
                    bridged = true;
                } else if (degI == 1 && degJ >= 2) {
                    if (ptDist(segs[i].a, bc.cI) < 1.0)
                        segs[i].a = bc.cJ;
                    else
                        segs[i].b = bc.cJ;
                    bridged = true;
                } else if (degJ == 1 && degI >= 2) {
                    if (ptDist(segs[j].a, bc.cJ) < 1.0)
                        segs[j].a = bc.cI;
                    else
                        segs[j].b = bc.cI;
                    bridged = true;
                }
            }
        }
    }

    // 5c) Proyección de rayo T-junction + imán en cono hacia vértices cercanos (ej. B-P -> B y A-Q -> Q)
    auto isOnInteriorOfOther = [&](const QPointF& p, int skipIdx) -> bool {
        for (int j = 0; j < segs.size(); ++j) {
            if (j == skipIdx)
                continue;
            double t = 0.0;
            if (ptToSegDist(p, segs[j].a, segs[j].b, &t) <= 3.5 && t > 0.03 && t < 0.97)
                return true;
        }
        return false;
    };
    const double maxRayLen = std::max(36.0, diagramDiag * 0.13);
    constexpr double kConeMaxRad = 22.0 * std::numbers::pi / 180.0;
    auto projectDanglingRays = [&]() {
        for (int i = 0; i < segs.size(); ++i) {
            const double lenI = ptDist(segs[i].a, segs[i].b);
            if (lenI < 20.0)
                continue;
            for (int endIdx = 0; endIdx < 2; ++endIdx) {
                QPointF& p = (endIdx == 0) ? segs[i].a : segs[i].b;
                const QPointF q = (endIdx == 0) ? segs[i].b : segs[i].a;
                if (degreeAt(p) != 1 || isOnInteriorOfOther(p, i))
                    continue;
                const QPointF u = (p - q) / lenI;
                double bestDist = maxRayLen + 1.0;
                QPointF bestTarget;

                // Primero buscar vértices existentes dentro del cono hacia adelante
                for (int j = 0; j < segs.size(); ++j) {
                    if (i == j)
                        continue;
                    for (const QPointF& candV : {segs[j].a, segs[j].b}) {
                        const QPointF w = candV - p;
                        const double d = std::hypot(w.x(), w.y());
                        const bool isJunction = (degreeAt(candV) >= 2);
                        const double maxCone = (isJunction && d <= 26.0)
                            ? (35.0 * std::numbers::pi / 180.0)
                            : kConeMaxRad;
                        if (d > 1.0 && d <= maxRayLen && angleBetweenDirs(u, w) <= maxCone && d < bestDist) {
                            bestDist = d;
                            bestTarget = candV;
                        }
                    }
                }

                // También comprobar intersección directa del rayo contra el interior de otro segmento
                for (int j = 0; j < segs.size(); ++j) {
                    if (i == j)
                        continue;
                    const QPointF v = segs[j].b - segs[j].a;
                    const double det = u.x() * (-v.y()) - u.y() * (-v.x());
                    if (std::abs(det) < 1e-6)
                        continue;
                    const QPointF rhs = segs[j].a - p;
                    const double s = (rhs.x() * (-v.y()) - rhs.y() * (-v.x())) / det;
                    const double t = (u.x() * rhs.y() - u.y() * rhs.x()) / det;
                    if (s > 1.0 && s <= maxRayLen && t >= -0.02 && t <= 1.02 && s < bestDist) {
                        bestDist = s;
                        bestTarget = p + u * s;
                    }
                }
                if (bestDist <= maxRayLen)
                    p = bestTarget;
            }
        }
    };
    projectDanglingRays();

    // 5c2) Cierre mutuo de esquinas respaldado por tinta real: si dos extremos libres apuntan
    // uno hacia el otro y sus rectas se cruzan sobre tinta original (sin inventar esquinas vacías).
    auto hasRawInkAround = [&](const QPointF& pt, int radius) -> bool {
        if (rawInkMask.size() != size_t(W) * size_t(H))
            return false;
        const int ix = qRound(pt.x());
        const int iy = qRound(pt.y());
        for (int dy = -radius; dy <= radius; ++dy) {
            const int ny = iy + dy;
            if (ny < 0 || ny >= H)
                continue;
            for (int dx = -radius; dx <= radius; ++dx) {
                const int nx = ix + dx;
                if (nx >= 0 && nx < W && rawInkMask[size_t(ny * W + nx)])
                    return true;
            }
        }
        return false;
    };
    const double maxCornerRay = std::clamp(diagramDiag * 0.22, 30.0, 42.0);
    constexpr double kMinCornerSin = 0.35;
    for (int i = 0; i < segs.size(); ++i) {
        if (segs[i].pattern != LinePattern::Solid)
            continue;
        for (int j = i + 1; j < segs.size(); ++j) {
            if (segs[j].pattern != LinePattern::Solid)
                continue;
            const double lenI0 = ptDist(segs[i].a, segs[i].b);
            const double lenJ0 = ptDist(segs[j].a, segs[j].b);
            if (lenI0 < 30.0 || lenJ0 < 30.0)
                continue;
            for (int endI = 0; endI < 2; ++endI) {
                QPointF& pI = (endI == 0) ? segs[i].a : segs[i].b;
                const QPointF qI = (endI == 0) ? segs[i].b : segs[i].a;
                if (degreeAt(pI) != 1 || isOnInteriorOfOther(pI, i))
                    continue;
                const double lenI = ptDist(pI, qI);
                if (lenI < 30.0)
                    continue;
                const QPointF uI = (pI - qI) / lenI;
                for (int endJ = 0; endJ < 2; ++endJ) {
                    QPointF& pJ = (endJ == 0) ? segs[j].a : segs[j].b;
                    const QPointF qJ = (endJ == 0) ? segs[j].b : segs[j].a;
                    if (degreeAt(pJ) != 1 || isOnInteriorOfOther(pJ, j))
                        continue;
                    const double lenJ = ptDist(pJ, qJ);
                    if (lenJ < 30.0)
                        continue;
                    const QPointF uJ = (pJ - qJ) / lenJ;
                    const double det = uI.x() * (-uJ.y()) - uI.y() * (-uJ.x());
                    if (std::abs(det) < kMinCornerSin)
                        continue;
                    const QPointF rhs = pJ - pI;
                    const double sI = (rhs.x() * (-uJ.y()) - rhs.y() * (-uJ.x())) / det;
                    const double sJ = (uI.x() * rhs.y() - uI.y() * rhs.x()) / det;
                    if (sI <= 0.5 || sI > maxCornerRay || sI > lenI * 0.42)
                        continue;
                    if (sJ <= 0.5 || sJ > maxCornerRay || sJ > lenJ * 0.42)
                        continue;
                    const QPointF X = pI + uI * sI;
                    if (X.x() < 0.0 || X.x() >= double(W) || X.y() < 0.0 || X.y() >= double(H))
                        continue;
                    if (hasRawInkAround(X, 6)) {
                        pI = X;
                        pJ = X;
                    }
                }
            }
        }
    }

    // 5d) Descartar micro-segmentos residuales de uniones gruesas (< 4.5% de la diagonal)
    const double minCleanSegLen = std::max(14.0, diagramDiag * 0.045);
    {
        QVector<Seg2D> filtered;
        for (const Seg2D& s : segs) {
            if (ptDist(s.a, s.b) >= minCleanSegLen)
                filtered.push_back(s);
        }
        if (!filtered.isEmpty())
            segs = filtered;
    }
    pruneDanglingSpurs();
    projectDanglingRays();

    // 5e) Recortar colitas cortas de sobre-extensión que cruzan otra arista en un vértice/T-junction
    const double maxOvershoot = std::clamp(diagramDiag * 0.11, 18.0, 34.0);
    constexpr double kMinCrossSin = 0.30;
    for (int i = 0; i < segs.size(); ++i) {
        const double lenI = ptDist(segs[i].a, segs[i].b);
        if (lenI < 24.0)
            continue;
        for (int endIdx = 0; endIdx < 2; ++endIdx) {
            QPointF& p = (endIdx == 0) ? segs[i].a : segs[i].b;
            const QPointF q = (endIdx == 0) ? segs[i].b : segs[i].a;
            if (degreeAt(p) != 1)
                continue;
            const double curLenI = ptDist(p, q);
            if (curLenI < 24.0)
                continue;
            const QPointF dir = (p - q) / curLenI;
            double bestS = curLenI + 1.0;
            QPointF bestX;
            int bestJ = -1;
            for (int j = 0; j < segs.size(); ++j) {
                if (j == i)
                    continue;
                const QPointF v = segs[j].b - segs[j].a;
                const double lenJ = std::hypot(v.x(), v.y());
                if (lenJ < 18.0)
                    continue;
                const double det = dir.x() * (-v.y()) - dir.y() * (-v.x());
                if (std::abs(det) / lenJ < kMinCrossSin)
                    continue;
                const QPointF rhs = segs[j].a - q;
                const double s = (rhs.x() * (-v.y()) - rhs.y() * (-v.x())) / det;
                const double t = (dir.x() * rhs.y() - dir.y() * rhs.x()) / det;
                const double tailLen = curLenI - s;
                if (t >= -0.05 && t <= 1.05 && tailLen > 0.5 && tailLen <= maxOvershoot
                    && tailLen < curLenI * 0.25 && s < bestS) {
                    bestS = s;
                    bestX = q + dir * s;
                    bestJ = j;
                }
            }
            if (bestJ >= 0) {
                p = bestX;
                if (ptDist(bestX, segs[bestJ].a) <= 8.0 && degreeAt(segs[bestJ].a) == 1)
                    segs[bestJ].a = bestX;
                else if (ptDist(bestX, segs[bestJ].b) <= 8.0 && degreeAt(segs[bestJ].b) == 1)
                    segs[bestJ].b = bestX;
            }
        }
    }

    // 6) Fusión global de segmentos colineales INCLUSO a través de uniones (deg >= 3),
    // para que aristas largas como AC, BP o BQ queden como UN solo segmento continuo
    // en vez de quedar troceadas en pedacitos al editar por vértices.
    constexpr double kFullMergeRad = 8.5 * std::numbers::pi / 180.0;
    bool mergedAcross = true;
    while (mergedAcross) {
        mergedAcross = false;
        for (int i = 0; i < segs.size() && !mergedAcross; ++i) {
            for (int j = i + 1; j < segs.size() && !mergedAcross; ++j) {
                if (segs[i].pattern != segs[j].pattern)
                    continue;
                QPointF shared, otherI, otherJ;
                bool share = false;
                if (ptDist(segs[i].a, segs[j].a) < 3.0) {
                    shared = segs[i].a; otherI = segs[i].b; otherJ = segs[j].b; share = true;
                } else if (ptDist(segs[i].a, segs[j].b) < 3.0) {
                    shared = segs[i].a; otherI = segs[i].b; otherJ = segs[j].a; share = true;
                } else if (ptDist(segs[i].b, segs[j].a) < 3.0) {
                    shared = segs[i].b; otherI = segs[i].a; otherJ = segs[j].b; share = true;
                } else if (ptDist(segs[i].b, segs[j].b) < 3.0) {
                    shared = segs[i].b; otherI = segs[i].a; otherJ = segs[j].a; share = true;
                }
                if (!share)
                    continue;
                const QPointF dir1 = shared - otherI;
                const QPointF dir2 = otherJ - shared;
                if (angleBetweenDirs(dir1, dir2) <= kFullMergeRad) {
                    double t = 0.0;
                    const double d = ptToSegDist(shared, otherI, otherJ, &t);
                    if (d <= 6.5 && t > 0.03 && t < 0.97) {
                        const QPointF snapped = otherI + (otherJ - otherI) * t;
                        // Alinear cualquier otro segmento que terminaba en `shared` sobre la recta fusionada
                        for (int k = 0; k < segs.size(); ++k) {
                            if (k == i || k == j)
                                continue;
                            if (ptDist(segs[k].a, shared) < 3.0)
                                segs[k].a = snapped;
                            if (ptDist(segs[k].b, shared) < 3.0)
                                segs[k].b = snapped;
                        }
                        segs[i] = Seg2D{otherI, otherJ, segs[i].pattern, segs[i].ending, segs[i].color};
                        segs.removeAt(j);
                        mergedAcross = true;
                    }
                }
            }
        }
    }
    // 7) Eliminar barritas diagonales cortas en esquinas (marcas de ángulo α/θ que sobrevivieron como cuerda corta)
    const double maxCornerChord = std::max(26.0, diagramDiag * 0.16);
    const double maxCornerLeg = std::max(34.0, diagramDiag * 0.21);
    const double maxCornerArea2 = 0.036 * diagramDiag * diagramDiag;
    for (int i = segs.size() - 1; i >= 0; --i) {
        const double len = ptDist(segs[i].a, segs[i].b);
        if (len > maxCornerChord)
            continue;
        if (degreeAt(segs[i].a) < 2 || degreeAt(segs[i].b) < 2)
            continue;
        bool isTinyCornerChord = false;
        for (int j = 0; j < segs.size() && !isTinyCornerChord; ++j) {
            if (j == i)
                continue;
            QPointF v;
            if (ptDist(segs[j].a, segs[i].a) < 3.0)
                v = segs[j].b;
            else if (ptDist(segs[j].b, segs[i].a) < 3.0)
                v = segs[j].a;
            else
                continue;
            const double leg1 = ptDist(v, segs[i].a);
            if (leg1 > maxCornerLeg || leg1 < 5.0)
                continue;
            for (int k = 0; k < segs.size(); ++k) {
                if (k == i || k == j)
                    continue;
                const bool connects = (ptDist(segs[k].a, v) < 3.0 && ptDist(segs[k].b, segs[i].b) < 3.0) ||
                                      (ptDist(segs[k].b, v) < 3.0 && ptDist(segs[k].a, segs[i].b) < 3.0);
                if (!connects)
                    continue;
                const double leg2 = ptDist(v, segs[i].b);
                if (leg2 > maxCornerLeg || leg2 < 5.0)
                    continue;
                const double area2 = std::abs((segs[i].a.x() - v.x()) * (segs[i].b.y() - v.y()) -
                                              (segs[i].b.x() - v.x()) * (segs[i].a.y() - v.y()));
                if (area2 < maxCornerArea2) {
                    isTinyCornerChord = true;
                    break;
                }
            }
        }
        if (isTinyCornerChord)
            segs.removeAt(i);
    }

    // 6b) Fusionar segmentos colineales paralelos solapados (elimina "telarañas" de segmentos uno encima de otro)
    constexpr double kOverlapAngleRad = 8.5 * std::numbers::pi / 180.0;
    bool mergedOverlap = true;
    while (mergedOverlap) {
        mergedOverlap = false;
        for (int i = 0; i < segs.size() && !mergedOverlap; ++i) {
            for (int j = i + 1; j < segs.size() && !mergedOverlap; ++j) {
                if (segs[i].pattern != segs[j].pattern)
                    continue;
                const QPointF di = segs[i].b - segs[i].a;
                const QPointF dj = segs[j].b - segs[j].a;
                const double li = std::hypot(di.x(), di.y());
                const double lj = std::hypot(dj.x(), dj.y());
                if (li < 4.0 || lj < 4.0)
                    continue;
                const double ang = angleBetweenDirs(di, dj);
                if (ang > kOverlapAngleRad && std::abs(ang - std::numbers::pi) > kOverlapAngleRad)
                    continue;
                const Seg2D& ref = (li >= lj) ? segs[i] : segs[j];
                const Seg2D& oth = (li >= lj) ? segs[j] : segs[i];
                const double refLen = std::max(li, lj);
                const QPointF u = (ref.b - ref.a) / refLen;
                const double perpA = std::abs((oth.a.x() - ref.a.x()) * u.y() - (oth.a.y() - ref.a.y()) * u.x());
                const double perpB = std::abs((oth.b.x() - ref.a.x()) * u.y() - (oth.b.y() - ref.a.y()) * u.x());
                if (std::max(perpA, perpB) > 5.0)
                    continue;
                const double tOthA = (oth.a.x() - ref.a.x()) * u.x() + (oth.a.y() - ref.a.y()) * u.y();
                const double tOthB = (oth.b.x() - ref.a.x()) * u.x() + (oth.b.y() - ref.a.y()) * u.y();
                const double oMin = std::min(tOthA, tOthB);
                const double oMax = std::max(tOthA, tOthB);
                if (oMax < -8.0 || oMin > refLen + 8.0)
                    continue;
                const double minT = std::min(0.0, oMin);
                const double maxT = std::max(refLen, oMax);
                const QPointF mA = ref.a + u * minT;
                const QPointF mB = ref.a + u * maxT;
                const QPointF oldPts[4] = {segs[i].a, segs[i].b, segs[j].a, segs[j].b};
                for (int k = 0; k < segs.size(); ++k) {
                    if (k == i || k == j)
                        continue;
                    for (QPointF* endPtr : {&segs[k].a, &segs[k].b}) {
                        bool attached = ptToSegDist(*endPtr, segs[i].a, segs[i].b) <= 3.5 ||
                                        ptToSegDist(*endPtr, segs[j].a, segs[j].b) <= 3.5;
                        if (!attached) {
                            for (const QPointF& op : oldPts) {
                                if (ptDist(*endPtr, op) <= 4.0) {
                                    attached = true;
                                    break;
                                }
                            }
                        }
                        if (attached) {
                            const double tk = std::clamp(
                                (endPtr->x() - mA.x()) * u.x() + (endPtr->y() - mA.y()) * u.y(),
                                0.0, maxT - minT);
                            *endPtr = mA + u * tk;
                        }
                    }
                }
                segs[i] = Seg2D{mA, mB, segs[i].pattern, segs[i].ending, segs[i].color};
                segs.removeAt(j);
                mergedOverlap = true;
            }
        }
    }
    prune();
}

// Ajuste sub-píxel de rectas por PCA (Total Least Squares) sobre la cadena del esqueleto:
// elimina el escalonado de ±1.5 px en diagonales y calcula cada vértice como la intersección
// analítica exacta de sus dos tramos adyacentes (con cota de desplazamiento <= 3.5 px).
void refinePolylineSubpixel(const QVector<QPointF>& chain, QVector<QPointF>& poly, bool closedLoop) {
    if (chain.size() < 6 || poly.size() < 2)
        return;
    const int nVerts = poly.size();
    const int nEdges = closedLoop ? nVerts : (nVerts - 1);
    if (nEdges < 1)
        return;

    struct FittedLine {
        bool valid = false;
        QPointF mean;
        QPointF dir; // unitario
    };
    QVector<FittedLine> lines(nEdges);

    // Asignar cada punto de la cadena a su arista más cercana y ajustar recta PCA
    QVector<QVector<QPointF>> buckets(nEdges);
    for (const QPointF& pt : chain) {
        int bestE = -1;
        double bestD = 5.0;
        for (int e = 0; e < nEdges; ++e) {
            const QPointF& a = poly[e];
            const QPointF& b = poly[(e + 1) % nVerts];
            const double d = ptToSegDist(pt, a, b);
            if (d < bestD) {
                bestD = d;
                bestE = e;
            }
        }
        if (bestE >= 0)
            buckets[bestE].push_back(pt);
    }

    for (int e = 0; e < nEdges; ++e) {
        const auto& pts = buckets[e];
        if (pts.size() < 5)
            continue;
        double mx = 0.0, my = 0.0;
        for (const QPointF& p : pts) {
            mx += p.x();
            my += p.y();
        }
        mx /= double(pts.size());
        my /= double(pts.size());
        double sxx = 0.0, syy = 0.0, sxy = 0.0;
        for (const QPointF& p : pts) {
            const double dx = p.x() - mx;
            const double dy = p.y() - my;
            sxx += dx * dx;
            syy += dy * dy;
            sxy += dx * dy;
        }
        const double ang = 0.5 * std::atan2(2.0 * sxy, sxx - syy);
        lines[e].valid = true;
        lines[e].mean = QPointF(mx, my);
        lines[e].dir = QPointF(std::cos(ang), std::sin(ang));
    }

    QVector<QPointF> refined = poly;
    for (int v = 0; v < nVerts; ++v) {
        if (!closedLoop && (v == 0 || v == nVerts - 1)) {
            const int e = (v == 0) ? 0 : (nEdges - 1);
            if (lines[e].valid) {
                const QPointF rel = poly[v] - lines[e].mean;
                const double t = rel.x() * lines[e].dir.x() + rel.y() * lines[e].dir.y();
                const QPointF proj = lines[e].mean + lines[e].dir * t;
                if (ptDist(proj, poly[v]) <= 2.5)
                    refined[v] = proj;
            }
            continue;
        }
        const int ePrev = (v - 1 + nEdges) % nEdges;
        const int eNext = v % nEdges;
        if (!lines[ePrev].valid || !lines[eNext].valid)
            continue;
        const QPointF& d1 = lines[ePrev].dir;
        const QPointF& d2 = lines[eNext].dir;
        const double det = d1.x() * (-d2.y()) - d1.y() * (-d2.x());
        if (std::abs(det) < 0.22)
            continue;
        const QPointF rhs = lines[eNext].mean - lines[ePrev].mean;
        const double s = (rhs.x() * (-d2.y()) - rhs.y() * (-d2.x())) / det;
        const QPointF inter = lines[ePrev].mean + d1 * s;
        if (std::isfinite(inter.x()) && std::isfinite(inter.y()) && ptDist(inter, poly[v]) <= 3.5)
            refined[v] = inter;
    }
    poly = std::move(refined);
}

// Reajuste analítico de vértices sobre la tinta limpia interior (excluye los cuellos en Y
// producidos por el adelgazamiento Zhang-Suen en ángulos agudos y uniones gruesas):
// 1) Ajusta por PCA la recta infinita (nx, ny, d) de cada segmento sólido (>= 24 px) usando
//    únicamente píxeles de tinta del tramo interior 18%..82% en una banda de ±3.5 px.
// 2) Resuelve cada vértice compartido (grado >= 2) como intersección exacta por mínimos cuadrados
//    min_V sum_k (n_k · V - d_k)^2 (ecuaciones normales 2x2 A^T A V = A^T b).
// 3) En uniones en T (extremo de i sobre el interior de j), intersecta las rectas reajustadas.
void refineVerticesByAnalyticalIntersection(QVector<Seg2D>& segs,
                                            const std::vector<uint8_t>& rawInkMask,
                                            int W,
                                            int H,
                                            double snapRadius) {
    if (segs.isEmpty() || W <= 0 || H <= 0 || rawInkMask.size() != size_t(W) * size_t(H))
        return;

    struct RefittedLine {
        bool valid = false;
        double nx = 0.0;
        double ny = 0.0;
        double d = 0.0;
    };

    constexpr double kMaxAngleChangeRad = 7.0 * std::numbers::pi / 180.0;
    constexpr double kPerpBand = 3.5;
    constexpr double kMinSin = 0.22; // ~12.7°
    const double maxMove = std::max(10.0, snapRadius * 1.1);

    QVector<RefittedLine> lines(segs.size());
    for (int i = 0; i < segs.size(); ++i) {
        const Seg2D& s = segs[i];
        if (s.pattern != LinePattern::Solid)
            continue;
        const double len = ptDist(s.a, s.b);
        if (len < 24.0)
            continue;
        const QPointF u = (s.b - s.a) / len;
        const QPointF n0(-u.y(), u.x());
        const double sMin = 0.18 * len;
        const double sMax = 0.82 * len;
        const QPointF p0 = s.a + u * sMin;
        const QPointF p1 = s.a + u * sMax;
        const QPointF mid = 0.5 * (p0 + p1);

        const int x0 = std::max(0, int(std::floor(std::min(p0.x(), p1.x()) - (kPerpBand + 1.0))));
        const int x1 = std::min(W - 1, int(std::ceil(std::max(p0.x(), p1.x()) + (kPerpBand + 1.0))));
        const int y0 = std::max(0, int(std::floor(std::min(p0.y(), p1.y()) - (kPerpBand + 1.0))));
        const int y1 = std::min(H - 1, int(std::ceil(std::max(p0.y(), p1.y()) + (kPerpBand + 1.0))));

        double sumX = 0.0, sumY = 0.0;
        double sumXX = 0.0, sumYY = 0.0, sumXY = 0.0;
        int count = 0;
        for (int y = y0; y <= y1; ++y) {
            const uint8_t* row = rawInkMask.data() + size_t(y) * size_t(W);
            for (int x = x0; x <= x1; ++x) {
                if (!row[x])
                    continue;
                const double dxA = double(x) - s.a.x();
                const double dyA = double(y) - s.a.y();
                const double projS = dxA * u.x() + dyA * u.y();
                if (projS < sMin || projS > sMax)
                    continue;
                const double perp = dxA * n0.x() + dyA * n0.y();
                if (std::abs(perp) > kPerpBand)
                    continue;
                const double rx = double(x) - mid.x();
                const double ry = double(y) - mid.y();
                sumX += rx;
                sumY += ry;
                sumXX += rx * rx;
                sumYY += ry * ry;
                sumXY += rx * ry;
                ++count;
            }
        }
        if (count < 12)
            continue;

        const double invN = 1.0 / double(count);
        const double mx = sumX * invN;
        const double my = sumY * invN;
        const double cxx = sumXX * invN - mx * mx;
        const double cyy = sumYY * invN - my * my;
        const double cxy = sumXY * invN - mx * my;
        const double tr = cxx + cyy;
        const double diff = cxx - cyy;
        const double disc = std::sqrt(std::max(0.0, diff * diff + 4.0 * cxy * cxy));
        const double lam1 = 0.5 * (tr + disc);
        const double lam2 = std::max(0.0, 0.5 * (tr - disc));
        const double rms = std::sqrt(lam2);
        if (rms >= 2.2 || lam1 <= 4.0 * std::max(lam2, 1e-4))
            continue;

        const double ang = 0.5 * std::atan2(2.0 * cxy, diff);
        const double dirX = std::cos(ang);
        const double dirY = std::sin(ang);
        const double dot = std::clamp(std::abs(dirX * u.x() + dirY * u.y()), 0.0, 1.0);
        if (std::acos(dot) >= kMaxAngleChangeRad)
            continue;

        const double nx = -dirY;
        const double ny = dirX;
        const double meanX = mid.x() + mx;
        const double meanY = mid.y() + my;
        lines[i] = RefittedLine{true, nx, ny, nx * meanX + ny * meanY};
    }

    // 1) Agrupar extremos en vértices compartidos (radio 2.5 px)
    struct EndpointRef {
        int segIdx = -1;
        int endIdx = 0; // 0 = a, 1 = b
    };
    struct VertexCluster {
        QPointF pos;
        QVector<EndpointRef> refs;
    };
    QVector<VertexCluster> clusters;
    for (int i = 0; i < segs.size(); ++i) {
        for (int endIdx = 0; endIdx < 2; ++endIdx) {
            const QPointF p = (endIdx == 0) ? segs[i].a : segs[i].b;
            int found = -1;
            double bestD = 2.5;
            for (int ci = 0; ci < clusters.size(); ++ci) {
                const double d = ptDist(p, clusters[ci].pos);
                if (d < bestD) {
                    bestD = d;
                    found = ci;
                }
            }
            if (found >= 0) {
                const int n = clusters[found].refs.size();
                clusters[found].pos = QPointF((clusters[found].pos.x() * n + p.x()) / double(n + 1),
                                              (clusters[found].pos.y() * n + p.y()) / double(n + 1));
                clusters[found].refs.push_back({i, endIdx});
            } else {
                clusters.push_back({p, {{i, endIdx}}});
            }
        }
    }

    // 2) Intersección analítica exacta por mínimos cuadrados en cada vértice de grado >= 2
    for (VertexCluster& vc : clusters) {
        if (vc.refs.size() < 2)
            continue;

        QVector<int> activeLines;
        for (const EndpointRef& r : vc.refs) {
            if (lines[r.segIdx].valid && !activeLines.contains(r.segIdx))
                activeLines.push_back(r.segIdx);
        }
        // Si el vértice compartido cae además sobre el interior de otro segmento (unión en T múltiple),
        // incluir su recta reajustada para anclar el vértice exactamente sobre la base.
        for (int j = 0; j < segs.size(); ++j) {
            if (!lines[j].valid || activeLines.contains(j))
                continue;
            double t = 0.0;
            if (ptToSegDist(vc.pos, segs[j].a, segs[j].b, &t) <= 4.0 && t > 0.04 && t < 0.96)
                activeLines.push_back(j);
        }
        if (activeLines.size() < 2)
            continue;

        bool wellConditioned = false;
        for (int a = 0; a < activeLines.size() && !wellConditioned; ++a) {
            const RefittedLine& la = lines[activeLines[a]];
            for (int b = a + 1; b < activeLines.size(); ++b) {
                const RefittedLine& lb = lines[activeLines[b]];
                const double sinAng = std::abs(la.nx * lb.ny - la.ny * lb.nx);
                if (sinAng >= kMinSin) {
                    wellConditioned = true;
                    break;
                }
            }
        }
        if (!wellConditioned)
            continue;

        double a00 = 0.0, a01 = 0.0, a11 = 0.0;
        double b0 = 0.0, b1 = 0.0;
        for (int sIdx : activeLines) {
            const RefittedLine& ln = lines[sIdx];
            a00 += ln.nx * ln.nx;
            a01 += ln.nx * ln.ny;
            a11 += ln.ny * ln.ny;
            b0 += ln.nx * ln.d;
            b1 += ln.ny * ln.d;
        }
        const double det = a00 * a11 - a01 * a01;
        if (det < 0.04)
            continue;
        const double vx = (a11 * b0 - a01 * b1) / det;
        const double vy = (-a01 * b0 + a00 * b1) / det;
        if (!std::isfinite(vx) || !std::isfinite(vy))
            continue;
        if (vx < 0.0 || vx > double(W - 1) || vy < 0.0 || vy > double(H - 1))
            continue;

        const QPointF vNew(vx, vy);
        if (ptDist(vNew, vc.pos) > maxMove)
            continue;

        // Evitar colapsar cualquier segmento incidente
        bool collapses = false;
        for (const EndpointRef& r : vc.refs) {
            const QPointF other = (r.endIdx == 0) ? segs[r.segIdx].b : segs[r.segIdx].a;
            if (ptDist(vNew, other) < 8.0) {
                collapses = true;
                break;
            }
        }
        if (collapses)
            continue;

        vc.pos = vNew;
        for (const EndpointRef& r : vc.refs) {
            if (r.endIdx == 0)
                segs[r.segIdx].a = vNew;
            else
                segs[r.segIdx].b = vNew;
        }
    }

    // 3) Uniones en T (extremo de grado 1 sobre el interior de otro segmento) y proyección suave
    //    de extremos libres sobre su propia recta reajustada.
    for (const VertexCluster& vc : clusters) {
        if (vc.refs.size() != 1)
            continue;
        const int i = vc.refs[0].segIdx;
        const int endIdx = vc.refs[0].endIdx;
        if (!lines[i].valid)
            continue;
        QPointF& p = (endIdx == 0) ? segs[i].a : segs[i].b;
        const QPointF other = (endIdx == 0) ? segs[i].b : segs[i].a;

        bool resolvedT = false;
        double bestDistT = 4.5;
        QPointF bestV;
        for (int j = 0; j < segs.size(); ++j) {
            if (j == i || !lines[j].valid)
                continue;
            double t = 0.0;
            const double dSeg = ptToSegDist(p, segs[j].a, segs[j].b, &t);
            if (dSeg > bestDistT || t <= 0.04 || t >= 0.96)
                continue;
            const RefittedLine& li = lines[i];
            const RefittedLine& lj = lines[j];
            const double det = li.nx * lj.ny - li.ny * lj.nx;
            if (std::abs(det) < kMinSin)
                continue;
            const double vx = (li.d * lj.ny - li.ny * lj.d) / det;
            const double vy = (li.nx * lj.d - li.d * lj.nx) / det;
            if (!std::isfinite(vx) || !std::isfinite(vy))
                continue;
            if (vx < 0.0 || vx > double(W - 1) || vy < 0.0 || vy > double(H - 1))
                continue;
            const QPointF cand(vx, vy);
            double tCand = 0.0;
            ptToSegDist(cand, segs[j].a, segs[j].b, &tCand);
            if (ptDist(cand, p) <= maxMove && ptDist(cand, other) >= 8.0 && tCand > 0.02 && tCand < 0.98) {
                bestDistT = dSeg;
                bestV = cand;
                resolvedT = true;
            }
        }
        if (resolvedT) {
            p = bestV;
        } else {
            const RefittedLine& li = lines[i];
            const double signedOff = li.nx * p.x() + li.ny * p.y() - li.d;
            if (std::abs(signedOff) <= 3.5) {
                const QPointF proj(p.x() - signedOff * li.nx, p.y() - signedOff * li.ny);
                if (proj.x() >= 0.0 && proj.x() <= double(W - 1) && proj.y() >= 0.0 && proj.y() <= double(H - 1)
                    && ptDist(proj, other) >= 8.0) {
                    p = proj;
                }
            }
        }
    }
}

struct EllipseFit {
    bool valid = false;
    QPointF center;
    double rx = 0.0;
    double ry = 0.0;
    double rmsErr = 0.0;
    double maxErr = 0.0;
};

// Ajuste de elipse alineada a ejes (común en cilindros, conos, órbitas y proyecciones 3D).
EllipseFit fitAxisAlignedEllipse(const QVector<QPointF>& pts, bool closedLoop) {
    EllipseFit res;
    if (!closedLoop || pts.size() < 20)
        return res;
    double minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
    for (const QPointF& p : pts) {
        minX = std::min(minX, p.x());
        maxX = std::max(maxX, p.x());
        minY = std::min(minY, p.y());
        maxY = std::max(maxY, p.y());
    }
    const double rx = 0.5 * (maxX - minX);
    const double ry = 0.5 * (maxY - minY);
    if (std::min(rx, ry) < 10.0)
        return res;
    const double ratio = std::max(rx, ry) / std::min(rx, ry);
    if (ratio < 1.16 || ratio > 5.0)
        return res;
    const QPointF center(0.5 * (minX + maxX), 0.5 * (minY + maxY));

    double sumSq = 0.0;
    double maxErr = 0.0;
    int quadMask = 0;
    for (const QPointF& p : pts) {
        const double nx = (p.x() - center.x()) / rx;
        const double ny = (p.y() - center.y()) / ry;
        const double normR = std::hypot(nx, ny);
        const double err = std::abs(normR - 1.0);
        sumSq += err * err;
        maxErr = std::max(maxErr, err);
        const int q = (nx >= 0.0 ? 1 : 0) + (ny >= 0.0 ? 2 : 0);
        quadMask |= (1 << q);
    }
    if (quadMask != 0xF)
        return res;
    res.rmsErr = std::sqrt(sumSq / double(pts.size()));
    res.maxErr = maxErr;
    res.center = center;
    res.rx = rx;
    res.ry = ry;
    res.valid = (res.rmsErr < 0.062 && res.maxErr < 0.145);
    return res;
}

// Muestrea el color semántico real de un trazo/curva en la imagen RGB de trabajo.
// Si es tinta neutra (negro/gris/blanco) devuelve fallbackInk; si tiene saturación real
// (rojo, azul, verde, naranja, morado) lo adapta para garantizar contraste sobre darkCanvas.
QColor sampleSemanticInkColor(const QImage& rgbWork,
                              const std::vector<uint8_t>& rawInkMask,
                              const QVector<QPointF>& samplePts,
                              const QColor& fallbackInk,
                              bool darkCanvas) {
    if (rgbWork.isNull() || samplePts.isEmpty())
        return fallbackInk;
    const int W = rgbWork.width();
    const int H = rgbWork.height();
    std::vector<int> rVals, gVals, bVals;
    rVals.reserve(size_t(samplePts.size()));
    gVals.reserve(size_t(samplePts.size()));
    bVals.reserve(size_t(samplePts.size()));

    for (const QPointF& pt : samplePts) {
        const int cx = qRound(pt.x());
        const int cy = qRound(pt.y());
        bool found = false;
        QRgb bestRgb = 0;
        int bestSat = -1;
        for (int dy = -2; dy <= 2; ++dy) {
            const int y = cy + dy;
            if (y < 0 || y >= H)
                continue;
            const QRgb* row = reinterpret_cast<const QRgb*>(rgbWork.constScanLine(y));
            for (int dx = -2; dx <= 2; ++dx) {
                const int x = cx + dx;
                if (x < 0 || x >= W || !rawInkMask[size_t(y * W + x)])
                    continue;
                const QRgb px = row[x];
                const int r = qRed(px), g = qGreen(px), b = qBlue(px);
                const int sat = std::max({r, g, b}) - std::min({r, g, b});
                if (sat > bestSat) {
                    bestSat = sat;
                    bestRgb = px;
                    found = true;
                }
            }
        }
        if (found) {
            rVals.push_back(qRed(bestRgb));
            gVals.push_back(qGreen(bestRgb));
            bVals.push_back(qBlue(bestRgb));
        }
    }
    if (rVals.size() < 3)
        return fallbackInk;
    const size_t mid = rVals.size() / 2;
    std::nth_element(rVals.begin(), rVals.begin() + mid, rVals.end());
    std::nth_element(gVals.begin(), gVals.begin() + mid, gVals.end());
    std::nth_element(bVals.begin(), bVals.begin() + mid, bVals.end());
    const QColor rawCol(rVals[mid], gVals[mid], bVals[mid]);
    int h = 0, s = 0, v = 0;
    rawCol.getHsv(&h, &s, &v);
    if (s < 46)
        return fallbackInk;
    if (darkCanvas) {
        v = std::max(v, 220);
        s = std::clamp(s, 110, 215);
    } else {
        v = std::min(v, 185);
        s = std::max(s, 125);
    }
    return QColor::fromHsv(h, s, v);
}

struct CircleRecord {
    QPointF center;
    double radius = 0.0;
    bool isArc = false;
    QPointF p1;
    QPointF p2;
    QColor color;
};

struct EllipseRecord {
    QPointF center;
    double rx = 0.0;
    double ry = 0.0;
    QColor color;
};

// Fusiona arcos concéntricos en espacio de trabajo (antes de mapear al mundo) para que
// el imán círculo-segmento trabaje ya sobre las circunferencias completas.
QVector<CircleRecord> mergeConcentricArcsInWorkSpace(const QVector<CircleRecord>& input) {
    QVector<CircleRecord> merged;
    std::vector<bool> used(size_t(input.size()), false);
    for (int i = 0; i < input.size(); ++i) {
        if (used[size_t(i)])
            continue;
        const CircleRecord& base = input[i];
        if (!base.isArc) {
            merged.push_back(base);
            used[size_t(i)] = true;
            continue;
        }
        QVector<int> group = {i};
        double sumCx = base.center.x(), sumCy = base.center.y(), sumR = base.radius;
        for (int j = i + 1; j < input.size(); ++j) {
            if (used[size_t(j)] || !input[j].isArc)
                continue;
            const double tol = std::max(6.0, 0.10 * std::max(base.radius, input[j].radius));
            if (ptDist(base.center, input[j].center) <= tol &&
                std::abs(base.radius - input[j].radius) <= tol) {
                group.push_back(j);
                sumCx += input[j].center.x();
                sumCy += input[j].center.y();
                sumR += input[j].radius;
            }
        }
        if (group.size() >= 2) {
            CircleRecord full;
            full.center = QPointF(sumCx / double(group.size()), sumCy / double(group.size()));
            full.radius = sumR / double(group.size());
            full.isArc = false;
            full.color = base.color;
            merged.push_back(full);
            for (int idx : group)
                used[size_t(idx)] = true;
        } else {
            merged.push_back(base);
            used[size_t(i)] = true;
        }
    }
    return merged;
}

// Imán Círculo ↔ Recta: ancla extremos cercanos al centro exacto de una circunferencia
// o los proyecta radialmente sobre la circunferencia exacta (radios, cuerdas, inscritos, tangentes).
void snapSegmentsToCircles(QVector<Seg2D>& segs, const QVector<CircleRecord>& circles, double snapTol) {
    if (segs.isEmpty() || circles.isEmpty())
        return;
    const double tol = std::clamp(snapTol, 4.5, 11.0);

    // Mantener vértices compartidos sincronizados al proyectar
    QVector<QPointF> origVerts;
    QVector<QPointF> newVerts;
    auto findVert = [&](const QPointF& p) -> int {
        for (int i = 0; i < origVerts.size(); ++i) {
            if (ptDist(origVerts[i], p) < 2.2)
                return i;
        }
        origVerts.push_back(p);
        newVerts.push_back(p);
        return int(origVerts.size()) - 1;
    };
    QVector<QPair<int, int>> segVerts;
    segVerts.reserve(segs.size());
    for (const Seg2D& s : segs)
        segVerts.push_back({findVert(s.a), findVert(s.b)});

    for (int vi = 0; vi < origVerts.size(); ++vi) {
        const QPointF p = origVerts[vi];
        double bestErr = tol + 1.0;
        QPointF bestTarget = p;
        for (const CircleRecord& c : circles) {
            const double dCenter = ptDist(p, c.center);
            if (dCenter <= tol && dCenter < bestErr) {
                bestErr = dCenter;
                bestTarget = c.center;
            }
            const double rimErr = std::abs(dCenter - c.radius);
            if (dCenter > 4.0 && rimErr <= tol && rimErr < bestErr) {
                bestErr = rimErr;
                bestTarget = c.center + (p - c.center) * (c.radius / dCenter);
            }
        }
        if (bestErr <= tol)
            newVerts[vi] = bestTarget;
    }

    for (int i = 0; i < segs.size(); ++i) {
        segs[i].a = newVerts[segVerts[i].first];
        segs[i].b = newVerts[segVerts[i].second];
    }
}

// Regularización suave de paralelismo (±2.2°) entre segmentos largos con al menos un extremo libre
// (corrige ligera perspectiva sin deformar vértices ya compartidos).
void regularizeNearParallelSegments(QVector<Seg2D>& segs) {
    if (segs.size() < 2)
        return;
    constexpr double kMaxParRad = 2.2 * std::numbers::pi / 180.0;
    auto degreeAt = [&](const QPointF& p) {
        int deg = 0;
        for (const Seg2D& s : segs) {
            if (ptDist(s.a, p) < 2.5 || ptDist(s.b, p) < 2.5)
                ++deg;
        }
        return deg;
    };

    for (int i = 0; i < segs.size(); ++i) {
        const double li = ptDist(segs[i].a, segs[i].b);
        if (li < 36.0)
            continue;
        const QPointF ui = (segs[i].b - segs[i].a) / li;
        for (int j = i + 1; j < segs.size(); ++j) {
            const double lj = ptDist(segs[j].a, segs[j].b);
            if (lj < 28.0)
                continue;
            const QPointF uj = (segs[j].b - segs[j].a) / lj;
            const double dot = std::clamp(ui.x() * uj.x() + ui.y() * uj.y(), -1.0, 1.0);
            const double ang = std::acos(std::abs(dot));
            if (ang <= 0.004 || ang > kMaxParRad)
                continue;
            // Ajustar solo el más corto si tiene un extremo libre
            Seg2D& target = (li >= lj) ? segs[j] : segs[i];
            const QPointF refDir = (li >= lj) ? ui : uj;
            const bool freeA = (degreeAt(target.a) == 1);
            const bool freeB = (degreeAt(target.b) == 1);
            if (freeA == freeB && !freeA)
                continue;
            const QPointF curVec = target.b - target.a;
            const double len = std::hypot(curVec.x(), curVec.y());
            const double sign = (curVec.x() * refDir.x() + curVec.y() * refDir.y()) >= 0.0 ? 1.0 : -1.0;
            const QPointF aligned = refDir * (sign * len);
            if (freeB && !freeA) {
                target.b = target.a + aligned;
            } else if (freeA && !freeB) {
                target.a = target.b - aligned;
            } else {
                const QPointF mid = 0.5 * (target.a + target.b);
                target.a = mid - aligned * 0.5;
                target.b = mid + aligned * 0.5;
            }
        }
    }
}

// Embellecedor global de restricciones geométricas (proyección iterativa de restricciones, 4 pasadas):
// a) Colinealidad exacta de bases partidas (A—D—C con ceviana en D).
// b) Incidencia exacta sobre circunferencias (cuerdas, diámetros, inscritos) y tangencia exacta d(O, L) = R.
// c) Ortogonalidad exacta de 90° en vértices con marca de ángulo recto detectada.
void beautifyGeometryConstraints(QVector<Seg2D>& segs,
                                 const QVector<CircleRecord>& circles,
                                 QVector<std::array<QPointF, 3>>& rightAngleMarks) {
    if (segs.isEmpty())
        return;

    // Construir grafo de vértices compartidos (radio 2.5 px) para mantener conectividad exacta
    QVector<QPointF> verts;
    auto vertIdx = [&](const QPointF& p) -> int {
        for (int i = 0; i < verts.size(); ++i) {
            if (ptDist(verts[i], p) < 2.5)
                return i;
        }
        verts.push_back(p);
        return int(verts.size()) - 1;
    };
    QVector<QPair<int, int>> edges;
    edges.reserve(segs.size());
    for (const Seg2D& s : segs)
        edges.push_back({vertIdx(s.a), vertIdx(s.b)});

    QVector<QVector<int>> adjEdges(verts.size());
    for (int ei = 0; ei < edges.size(); ++ei) {
        adjEdges[edges[ei].first].push_back(ei);
        adjEdges[edges[ei].second].push_back(ei);
    }

    constexpr double kCollinearRad = 3.5 * std::numbers::pi / 180.0;
    constexpr double kRightTolRad = 5.0 * std::numbers::pi / 180.0;
    constexpr double kHalfPi = std::numbers::pi * 0.5;
    constexpr double kAxisFixedRad = 1.5 * std::numbers::pi / 180.0;
    constexpr int kIters = 4;

    auto isNearHV = [&](const QPointF& d) -> bool {
        const double angH = std::atan2(std::abs(d.y()), std::abs(d.x()));
        return (angH <= kAxisFixedRad || std::abs(angH - kHalfPi) <= kAxisFixedRad);
    };

    for (int iter = 0; iter < kIters; ++iter) {
        // (a) Colinealidad exacta de bases partidas (A—D—C)
        for (int dIdx = 0; dIdx < verts.size(); ++dIdx) {
            const auto& inc = adjEdges[dIdx];
            if (inc.size() < 2)
                continue;
            bool snapped = false;
            for (int p = 0; p < inc.size() && !snapped; ++p) {
                const int e1 = inc[p];
                const int aIdx = (edges[e1].first == dIdx) ? edges[e1].second : edges[e1].first;
                for (int q = p + 1; q < inc.size(); ++q) {
                    const int e2 = inc[q];
                    const int cIdx = (edges[e2].first == dIdx) ? edges[e2].second : edges[e2].first;
                    if (aIdx == cIdx)
                        continue;
                    const QPointF A = verts[aIdx];
                    const QPointF D = verts[dIdx];
                    const QPointF C = verts[cIdx];
                    if (ptDist(A, D) < 12.0 || ptDist(D, C) < 12.0)
                        continue;
                    if (angleBetweenDirs(D - A, C - D) >= kCollinearRad)
                        continue;
                    double t = 0.0;
                    const double dev = ptToSegDist(D, A, C, &t);
                    if (dev < 3.5 && t > 0.03 && t < 0.97) {
                        verts[dIdx] = A + (C - A) * t;
                        snapped = true;
                        break;
                    }
                }
            }
        }

        // (b) Incidencia sobre borde de circunferencia y tangencia exacta d(O, L) = R
        for (const CircleRecord& c : circles) {
            const double R = c.radius;
            if (R < 8.0)
                continue;
            const QPointF O = c.center;
            const double rimTol = std::max(4.0, 0.045 * R);
            const double tangTol = std::max(3.5, 0.04 * R);

            // b1) Proyectar vértices cercanos al borde exactamente sobre la circunferencia de radio R
            for (int vi = 0; vi < verts.size(); ++vi) {
                const double d = ptDist(verts[vi], O);
                if (d > 4.0 && std::abs(d - R) <= rimTol)
                    verts[vi] = O + (verts[vi] - O) * (R / d);
            }

            // b2) Ajustar rectas casi tangentes para lograr d(O, L) == R exactamente
            for (const auto& e : edges) {
                const QPointF A = verts[e.first];
                const QPointF B = verts[e.second];
                const double len = ptDist(A, B);
                if (len < 16.0)
                    continue;
                // No confundir una cuerda (ambos extremos sobre la circunferencia) con una tangente
                const double dA = ptDist(A, O);
                const double dB = ptDist(B, O);
                if (std::abs(dA - R) <= rimTol && std::abs(dB - R) <= rimTol)
                    continue;
                if (std::max(dA, dB) < R - 2.0)
                    continue;

                const QPointF dir = (B - A) / len;
                const double s = (O.x() - A.x()) * dir.x() + (O.y() - A.y()) * dir.y();
                if (s < -6.0 || s > len + 6.0)
                    continue;
                const QPointF foot = A + dir * s;
                const QPointF toFoot = foot - O;
                const double distToLine = std::hypot(toFoot.x(), toFoot.y());
                if (distToLine < 1e-3)
                    continue;
                const double err = distToLine - R;
                if (std::abs(err) <= tangTol) {
                    const QPointF normal = toFoot / distToLine;
                    const QPointF delta = normal * (R - distToLine);
                    verts[e.first] += delta;
                    verts[e.second] += delta;
                }
            }
        }

        // (c) Ortogonalidad exacta de 90° en marcas de ángulo recto detectadas
        for (const auto& mark : rightAngleMarks) {
            int vIdx = -1;
            double bestVD = 6.0;
            for (int vi = 0; vi < verts.size(); ++vi) {
                const double d = ptDist(verts[vi], mark[1]);
                if (d < bestVD) {
                    bestVD = d;
                    vIdx = vi;
                }
            }
            if (vIdx < 0 || adjEdges[vIdx].size() < 2)
                continue;

            const QPointF mDir1 = mark[0] - mark[1];
            const QPointF mDir2 = mark[2] - mark[1];
            int bestE1 = -1, bestE2 = -1;
            double bestAng1 = 12.0 * std::numbers::pi / 180.0;
            double bestAng2 = 12.0 * std::numbers::pi / 180.0;
            for (int ei : adjEdges[vIdx]) {
                const int oIdx = (edges[ei].first == vIdx) ? edges[ei].second : edges[ei].first;
                const QPointF d = verts[oIdx] - verts[vIdx];
                if (std::hypot(d.x(), d.y()) < 12.0)
                    continue;
                const double a1 = angleBetweenDirs(d, mDir1);
                if (a1 < bestAng1) {
                    bestAng1 = a1;
                    bestE1 = ei;
                }
                const double a2 = angleBetweenDirs(d, mDir2);
                if (a2 < bestAng2) {
                    bestAng2 = a2;
                    bestE2 = ei;
                }
            }
            if (bestE1 < 0 || bestE2 < 0 || bestE1 == bestE2)
                continue;

            const int o1 = (edges[bestE1].first == vIdx) ? edges[bestE1].second : edges[bestE1].first;
            const int o2 = (edges[bestE2].first == vIdx) ? edges[bestE2].second : edges[bestE2].first;
            const QPointF d1 = verts[o1] - verts[vIdx];
            const QPointF d2 = verts[o2] - verts[vIdx];
            const double l1 = std::hypot(d1.x(), d1.y());
            const double l2 = std::hypot(d2.x(), d2.y());
            if (l1 < 12.0 || l2 < 12.0)
                continue;
            const double ang = angleBetweenDirs(d1, d2);
            if (std::abs(ang - kHalfPi) > kRightTolRad || std::abs(ang - kHalfPi) <= 1e-4)
                continue;

            const double fixScore1 = (isNearHV(d1) ? 2.0 : 0.0) + (adjEdges[o1].size() >= 2 ? 1.0 : 0.0) + (l1 >= l2 ? 0.5 : 0.0);
            const double fixScore2 = (isNearHV(d2) ? 2.0 : 0.0) + (adjEdges[o2].size() >= 2 ? 1.0 : 0.0) + (l2 > l1 ? 0.5 : 0.0);
            const bool fixFirst = (fixScore1 >= fixScore2);
            const QPointF fixedDir = fixFirst ? (d1 / l1) : (d2 / l2);
            const QPointF moveDir = fixFirst ? (d2 / l2) : (d1 / l1);
            const int moveIdx = fixFirst ? o2 : o1;
            const double moveLen = fixFirst ? l2 : l1;

            const QPointF perpA(-fixedDir.y(), fixedDir.x());
            const QPointF perp = (perpA.x() * moveDir.x() + perpA.y() * moveDir.y() >= 0.0) ? perpA : -perpA;
            const QPointF newPt = verts[vIdx] + perp * moveLen;
            if (ptDist(newPt, verts[moveIdx]) <= 8.0)
                verts[moveIdx] = newPt;
        }
    }

    for (int i = 0; i < segs.size(); ++i) {
        segs[i].a = verts[edges[i].first];
        segs[i].b = verts[edges[i].second];
    }

    // Sincronizar vértice de las marcas de ángulo recto con los vértices embellecidos
    for (auto& mark : rightAngleMarks) {
        int bestV = -1;
        double bestD = 6.0;
        for (int vi = 0; vi < verts.size(); ++vi) {
            const double d = ptDist(verts[vi], mark[1]);
            if (d < bestD) {
                bestD = d;
                bestV = vi;
            }
        }
        if (bestV >= 0) {
            const QPointF shift = verts[bestV] - mark[1];
            mark[0] += shift;
            mark[1] = verts[bestV];
            mark[2] += shift;
        }
    }
}

// Detector global «Circle-First» (RANSAC determinístico + coherencia de tangente local + sustracción
// quirúrgica del esqueleto): encuentra 1 o muchas circunferencias aunque estén partidas en varios arcos
// por tangentes, secantes o por otras circunferencias cruzadas, sin confundirlas jamás con polígonos.
QVector<CircleRecord> extractCirclesFirstFromSkeleton(std::vector<uint8_t>& skel,
                                                      int W,
                                                      int H,
                                                      const QRect& roi,
                                                      const QImage& rgbWork,
                                                      const std::vector<uint8_t>& rawInkMask,
                                                      const QColor& fallbackInk,
                                                      bool preserveColors,
                                                      bool darkCanvas) {
    QVector<CircleRecord> found;
    if (roi.isEmpty())
        return found;

    struct SkelPt {
        int x = 0;
        int y = 0;
        double tx = 1.0; // tangente local unitaria
        double ty = 0.0;
        bool hasTangent = false;
        bool removed = false;
    };

    const int x0 = std::max(1, roi.left());
    const int y0 = std::max(1, roi.top());
    const int x1 = std::min(W - 2, roi.right());
    const int y1 = std::min(H - 2, roi.bottom());

    std::vector<SkelPt> pts;
    pts.reserve(4096);
    for (int y = y0; y <= y1; ++y) {
        const uint8_t* row = skel.data() + size_t(y) * size_t(W);
        for (int x = x0; x <= x1; ++x) {
            if (!row[x])
                continue;
            // Estimar tangente local con PCA en ventana 7x7 alrededor de (x, y)
            double mx = 0.0, my = 0.0;
            int cnt = 0;
            double lx[49], ly[49];
            const int wy0 = std::max(0, y - 3);
            const int wy1 = std::min(H - 1, y + 3);
            const int wx0 = std::max(0, x - 3);
            const int wx1 = std::min(W - 1, x + 3);
            for (int ny = wy0; ny <= wy1; ++ny) {
                const uint8_t* nrow = skel.data() + size_t(ny) * size_t(W);
                for (int nx = wx0; nx <= wx1; ++nx) {
                    if (nrow[nx] && cnt < 49) {
                        lx[cnt] = double(nx);
                        ly[cnt] = double(ny);
                        mx += double(nx);
                        my += double(ny);
                        ++cnt;
                    }
                }
            }
            SkelPt sp{x, y, 1.0, 0.0, false, false};
            if (cnt >= 4) {
                mx /= double(cnt);
                my /= double(cnt);
                double sxx = 0.0, syy = 0.0, sxy = 0.0;
                for (int k = 0; k < cnt; ++k) {
                    const double dx = lx[k] - mx;
                    const double dy = ly[k] - my;
                    sxx += dx * dx;
                    syy += dy * dy;
                    sxy += dx * dy;
                }
                const double tr = sxx + syy;
                const double diff = sxx - syy;
                const double disc = std::sqrt(std::max(0.0, diff * diff + 4.0 * sxy * sxy));
                const double lam1 = 0.5 * (tr + disc);
                const double lam2 = 0.5 * (tr - disc);
                // Solo aceptar tangente si no es un cruce en X/T isótropo
                if (lam1 > 1.2 && (lam1 / std::max(0.15, lam2)) >= 4.0) {
                    const double ang = 0.5 * std::atan2(2.0 * sxy, diff);
                    sp.tx = std::cos(ang);
                    sp.ty = std::sin(ang);
                    sp.hasTangent = true;
                }
            }
            pts.push_back(sp);
        }
    }

    if (pts.size() < 40)
        return found;

    const double minR = std::max(18.0, 0.055 * double(std::min(roi.width(), roi.height())));
    const double maxR = 0.56 * double(std::max(roi.width(), roi.height()));
    constexpr int kBins = 72; // 5° por sector
    constexpr int kMaxCircles = 8;

    auto circleFrom3Pts = [&](const QPointF& a, const QPointF& b, const QPointF& c,
                              QPointF& outCenter, double& outR) -> bool {
        const double d = 2.0 * (a.x() * (b.y() - c.y()) + b.x() * (c.y() - a.y()) + c.x() * (a.y() - b.y()));
        if (std::abs(d) < 1e-3)
            return false;
        const double a2 = a.x() * a.x() + a.y() * a.y();
        const double b2 = b.x() * b.x() + b.y() * b.y();
        const double c2 = c.x() * c.x() + c.y() * c.y();
        const double ux = (a2 * (b.y() - c.y()) + b2 * (c.y() - a.y()) + c2 * (a.y() - b.y())) / d;
        const double uy = (a2 * (c.x() - b.x()) + b2 * (a.x() - c.x()) + c2 * (b.x() - a.x())) / d;
        if (!std::isfinite(ux) || !std::isfinite(uy))
            return false;
        const double r = std::hypot(a.x() - ux, a.y() - uy);
        if (!std::isfinite(r) || r < minR || r > maxR)
            return false;
        // El centro debe caer razonablemente dentro o cerca del ROI
        if (ux < roi.left() - maxR * 0.35 || ux > roi.right() + maxR * 0.35 ||
            uy < roi.top() - maxR * 0.35 || uy > roi.bottom() + maxR * 0.35) {
            return false;
        }
        outCenter = QPointF(ux, uy);
        outR = r;
        return true;
    };

    struct EvalResult {
        bool valid = false;
        QPointF center;
        double radius = 0.0;
        double coverage = 0.0;
        double rmsErr = 1e9;
        double score = 0.0;
        std::vector<size_t> inliers;
    };

    auto evaluateCandidate = [&](const QPointF& c0, double r0) -> EvalResult {
        EvalResult res;
        if (r0 < minR || r0 > maxR)
            return res;
        const double tol0 = std::clamp(0.036 * r0, 2.2, 4.5);
        QVector<QPointF> roughInliers;
        roughInliers.reserve(256);
        for (size_t i = 0; i < pts.size(); ++i) {
            const SkelPt& sp = pts[i];
            if (sp.removed)
                continue;
            const double dx = double(sp.x) - c0.x();
            const double dy = double(sp.y) - c0.y();
            const double d = std::hypot(dx, dy);
            if (std::abs(d - r0) > tol0 || d < 4.0)
                continue;
            if (sp.hasTangent) {
                const double dot = std::abs((dx * sp.tx + dy * sp.ty) / d);
                if (dot > 0.34)
                    continue;
            }
            roughInliers.push_back(QPointF(sp.x, sp.y));
        }
        if (roughInliers.size() < 24)
            return res;

        // Refinar centro y radio con Kåsa sobre todos los inliers (incluso arcos desconectados)
        const CircleFit refit = fitCircleKasa(roughInliers, true);
        if (!refit.valid || refit.radius < minR || refit.radius > maxR)
            return res;

        const QPointF c = refit.center;
        const double r = refit.radius;
        const double tol = std::clamp(0.032 * r, 2.0, 3.8);
        std::array<uint8_t, kBins> bins{};
        double sumSq = 0.0;
        int filledBins = 0;
        res.inliers.reserve(roughInliers.size());
        for (size_t i = 0; i < pts.size(); ++i) {
            const SkelPt& sp = pts[i];
            if (sp.removed)
                continue;
            const double dx = double(sp.x) - c.x();
            const double dy = double(sp.y) - c.y();
            const double d = std::hypot(dx, dy);
            const double err = std::abs(d - r);
            if (err > tol || d < 4.0)
                continue;
            if (sp.hasTangent) {
                const double dot = std::abs((dx * sp.tx + dy * sp.ty) / d);
                if (dot > 0.32)
                    continue;
            }
            res.inliers.push_back(i);
            sumSq += err * err;
            double ang = std::atan2(dy, dx);
            if (ang < 0.0)
                ang += 2.0 * std::numbers::pi;
            const int b = std::clamp(int(ang / (2.0 * std::numbers::pi) * kBins), 0, kBins - 1);
            if (!bins[size_t(b)]) {
                bins[size_t(b)] = 1;
                ++filledBins;
            }
        }
        if (res.inliers.size() < 28)
            return res;

        const double cov = double(filledBins) / double(kBins);
        const double rms = std::sqrt(sumSq / double(res.inliers.size()));
        const double expectedArcPx = cov * 2.0 * std::numbers::pi * r;
        // Cobertura angular mínima 56% (~200°), RMS radial muy ajustado (rechaza hexágonos/octógonos)
        if (cov < 0.56 || rms > std::max(1.55, 0.021 * r) || double(res.inliers.size()) < expectedArcPx * 0.42)
            return res;

        // Comprobar que no sea un polígono regular con huecos periódicos: medir longitud máxima
        // de racha de bins vacíos y exigir que los inliers tengan buena distribución en >= 3 cuadrantes
        int quadMask = 0;
        for (int b = 0; b < kBins; ++b) {
            if (bins[size_t(b)])
                quadMask |= (1 << (b / (kBins / 4)));
        }
        int quads = ((quadMask & 1) != 0) + ((quadMask & 2) != 0) +
                    ((quadMask & 4) != 0) + ((quadMask & 8) != 0);
        if (quads < 3)
            return res;

        res.valid = true;
        res.center = c;
        res.radius = r;
        res.coverage = cov;
        res.rmsErr = rms;
        res.score = cov * double(res.inliers.size()) / (1.0 + rms);
        return res;
    };

    uint64_t rngState = 0x9E3779B97F4A7C15ULL;
    auto nextRand = [&]() -> uint32_t {
        rngState ^= rngState >> 12;
        rngState ^= rngState << 25;
        rngState ^= rngState >> 27;
        return uint32_t((rngState * 0x2545F4914F6CDD1DULL) >> 32);
    };

    for (int iter = 0; iter < kMaxCircles; ++iter) {
        std::vector<size_t> activeIdx;
        activeIdx.reserve(pts.size());
        for (size_t i = 0; i < pts.size(); ++i) {
            if (!pts[i].removed && pts[i].hasTangent)
                activeIdx.push_back(i);
        }
        if (activeIdx.size() < 40)
            break;

        EvalResult best;

        // 1) Semillas rápidas desde cadenas actuales del esqueleto (captura inmediata de arcos largos)
        const QVector<SkeletonChain> seedChains = extractSkeletonChains(skel, W, H, roi);
        for (const SkeletonChain& ch : seedChains) {
            if (ch.points.size() < 14)
                continue;
            const CircleFit cf = fitCircleKasa(ch.points, ch.closedLoop);
            if (!cf.valid || cf.radius < minR || cf.radius > maxR)
                continue;
            if (cf.rmsError > std::max(3.0, 0.045 * cf.radius))
                continue;
            const EvalResult ev = evaluateCandidate(cf.center, cf.radius);
            if (ev.valid && ev.score > best.score)
                best = ev;
        }

        // 2) RANSAC determinístico sobre ternas de píxeles activos con tangente coherente
        // (rescata circunferencias muy fragmentadas en 4..8 arcos cortos por cruces múltiples)
        constexpr int kTrials = 420;
        const size_t nAct = activeIdx.size();
        for (int t = 0; t < kTrials; ++t) {
            const SkelPt& p1 = pts[activeIdx[nextRand() % nAct]];
            const SkelPt& p2 = pts[activeIdx[nextRand() % nAct]];
            const SkelPt& p3 = pts[activeIdx[nextRand() % nAct]];
            const QPointF a(p1.x, p1.y), b(p2.x, p2.y), c(p3.x, p3.y);
            if (ptDist(a, b) < 16.0 || ptDist(b, c) < 16.0 || ptDist(a, c) < 16.0)
                continue;
            QPointF cc;
            double rr = 0.0;
            if (!circleFrom3Pts(a, b, c, cc, rr))
                continue;
            // Filtro rápido O(1): verificar que las 3 tangentes locales sean coherentes con el círculo
            auto tanOk = [&](const SkelPt& sp) -> bool {
                const double dx = double(sp.x) - cc.x();
                const double dy = double(sp.y) - cc.y();
                const double d = std::max(1.0, std::hypot(dx, dy));
                return std::abs((dx * sp.tx + dy * sp.ty) / d) <= 0.28;
            };
            if (!tanOk(p1) || !tanOk(p2) || !tanOk(p3))
                continue;
            const EvalResult ev = evaluateCandidate(cc, rr);
            if (ev.valid && ev.score > best.score)
                best = ev;
        }

        if (!best.valid)
            break;

        // Evitar duplicados concéntricos casi idénticos
        bool duplicate = false;
        for (const CircleRecord& prev : found) {
            if (ptDist(prev.center, best.center) <= std::max(6.0, 0.08 * best.radius) &&
                std::abs(prev.radius - best.radius) <= std::max(6.0, 0.08 * best.radius)) {
                duplicate = true;
                break;
            }
        }
        if (duplicate)
            break;

        CircleRecord rec;
        rec.center = best.center;
        rec.radius = best.radius;
        rec.isArc = false;
        if (preserveColors && !rgbWork.isNull()) {
            QVector<QPointF> samplePts;
            const size_t step = std::max<size_t>(1, best.inliers.size() / 24);
            for (size_t k = 0; k < best.inliers.size(); k += step) {
                const SkelPt& sp = pts[best.inliers[k]];
                samplePts.push_back(QPointF(sp.x, sp.y));
            }
            rec.color = sampleSemanticInkColor(rgbWork, rawInkMask, samplePts, fallbackInk, darkCanvas);
        } else {
            rec.color = fallbackInk;
        }
        found.push_back(rec);

        // Sustracción quirúrgica: retirar del esqueleto solo los píxeles cuya tangente pertenece a esta
        // circunferencia, preservando intactas las tangentes/secantes y otras circunferencias cruzadas.
        const double eraseTol = std::clamp(0.024 * best.radius, 1.8, 2.8);
        for (size_t i = 0; i < pts.size(); ++i) {
            SkelPt& sp = pts[i];
            if (sp.removed)
                continue;
            const double dx = double(sp.x) - best.center.x();
            const double dy = double(sp.y) - best.center.y();
            const double d = std::hypot(dx, dy);
            if (std::abs(d - best.radius) > eraseTol || d < 4.0)
                continue;
            if (sp.hasTangent) {
                const double dot = std::abs((dx * sp.tx + dy * sp.ty) / d);
                if (dot > 0.42)
                    continue; // Es una secante o tangente que cruza aquí -> NO borrar
            }
            sp.removed = true;
            skel[size_t(sp.y) * size_t(W) + size_t(sp.x)] = 0;
        }
    }

    if (!found.isEmpty())
        pruneSkeletonSpurs(skel, W, H, roi);

    return found;
}

// Detecta puntas de flecha (rellenas o en V) en extremos verdaderamente libres de segmentos sólidos
// (nunca en extremos que tocan otra arista o circunferencia).
void detectSegmentArrowheads(QVector<Seg2D>& segs,
                             const QVector<CircleRecord>& circles,
                             const std::vector<uint8_t>& rawInkMask,
                             int W,
                             int H) {
    if (segs.isEmpty() || rawInkMask.size() != size_t(W) * size_t(H))
        return;

    auto degreeAt = [&](const QPointF& p) {
        int deg = 0;
        for (const Seg2D& s : segs) {
            if (ptDist(s.a, p) < 5.0 || ptDist(s.b, p) < 5.0)
                ++deg;
        }
        return deg;
    };

    auto touchesOtherGeometry = [&](const QPointF& p, int selfIdx) -> bool {
        for (int j = 0; j < segs.size(); ++j) {
            if (j == selfIdx)
                continue;
            if (ptToSegDist(p, segs[j].a, segs[j].b) <= 10.0)
                return true;
        }
        for (const CircleRecord& c : circles) {
            const double d = ptDist(p, c.center);
            if (std::abs(d - c.radius) <= 10.0 || d <= 8.0)
                return true;
        }
        return false;
    };

    auto hasInk = [&](int x, int y) -> bool {
        return x >= 0 && x < W && y >= 0 && y < H && rawInkMask[size_t(y * W + x)] != 0;
    };

    auto measureSpread = [&](const QPointF& origin, const QPointF& perp, double& outPos, double& outNeg) {
        outPos = 0.0;
        outNeg = 0.0;
        for (int s = 1; s <= 15; ++s) {
            const int px = qRound(origin.x() + perp.x() * s);
            const int py = qRound(origin.y() + perp.y() * s);
            if (hasInk(px, py))
                outPos = double(s);
            const int nx = qRound(origin.x() - perp.x() * s);
            const int ny = qRound(origin.y() - perp.y() * s);
            if (hasInk(nx, ny))
                outNeg = double(s);
        }
    };

    auto hasArrowAt = [&](const QPointF& tip, const QPointF& inwardDir, double segLen, int selfIdx) -> bool {
        if (segLen < 28.0 || touchesOtherGeometry(tip, selfIdx))
            return false;
        const QPointF perp(-inwardDir.y(), inwardDir.x());

        // Una flecha real termina en espacio libre: comprobar que delante de la punta NO haya tinta
        int aheadHits = 0;
        for (int d = 4; d <= 10; d += 2) {
            const QPointF ahead = tip - inwardDir * double(d);
            if (hasInk(qRound(ahead.x()), qRound(ahead.y())))
                ++aheadHits;
        }
        if (aheadHits >= 2)
            return false;

        // Medir grosor base del cuerpo del segmento (lejos de la punta, sobre el eje)
        double shaftPos = 0.0, shaftNeg = 0.0;
        const double shaftD = std::min(segLen * 0.50, 42.0);
        measureSpread(tip + inwardDir * shaftD, perp, shaftPos, shaftNeg);
        const double shaftHalf = 0.5 * (shaftPos + shaftNeg);

        // Medir ancho muy cerca de la punta (d=1.5)
        double tipPos = 0.0, tipNeg = 0.0;
        measureSpread(tip + inwardDir * 1.5, perp, tipPos, tipNeg);
        const double tipHalf = 0.5 * (tipPos + tipNeg);

        // Buscar ensanchamiento simétrico característico de la punta de flecha en d = 5..26 px
        double peakSpan = 0.0;
        bool symmetricPeak = false;
        for (int d = 5; d <= 26; d += 2) {
            if (double(d) >= segLen * 0.40)
                break;
            double pS = 0.0, nS = 0.0;
            measureSpread(tip + inwardDir * double(d), perp, pS, nS);
            const double span = pS + nS;
            if (pS >= shaftHalf + 2.2 && nS >= shaftHalf + 2.2 &&
                std::abs(pS - nS) <= 3.5 && span >= 6.0 && span <= 28.0 &&
                span > peakSpan) {
                peakSpan = span;
                symmetricPeak = true;
            }
        }
        return symmetricPeak && (peakSpan >= (shaftPos + shaftNeg) + 4.5) && (tipHalf * 2.0 + 2.5 < peakSpan);
    };

    for (int i = 0; i < segs.size(); ++i) {
        Seg2D& s = segs[i];
        if (s.pattern != LinePattern::Solid)
            continue;
        const double len = ptDist(s.a, s.b);
        if (len < 28.0)
            continue;
        const QPointF u = (s.b - s.a) / len;
        const bool arrowAtB = (degreeAt(s.b) == 1) && hasArrowAt(s.b, -u, len, i);
        const bool arrowAtA = (degreeAt(s.a) == 1) && hasArrowAt(s.a, u, len, i);
        if (arrowAtA && arrowAtB) {
            s.ending = LineEnding::DoubleArrow;
        } else if (arrowAtB) {
            s.ending = LineEnding::Arrow;
        } else if (arrowAtA) {
            std::swap(s.a, s.b);
            s.ending = LineEnding::Arrow;
        }
    }
}

// Rescata arcos pequeños de ángulo (ej. α, θ) entre dos rayos salientes de un vértice común.
QVector<std::array<QPointF, 3>> detectAngleArcMarks(const QVector<SkeletonChain>& arcCands,
                                                    const QVector<Seg2D>& segs,
                                                    const QVector<std::array<QPointF, 3>>& existingRightAngles) {
    QVector<std::array<QPointF, 3>> out;
    if (arcCands.isEmpty() || segs.size() < 2)
        return out;

    QVector<QPointF> vertices;
    auto addV = [&](const QPointF& p) {
        for (const QPointF& v : vertices) {
            if (ptDist(v, p) < 4.5)
                return;
        }
        vertices.push_back(p);
    };
    for (const Seg2D& s : segs) {
        addV(s.a);
        addV(s.b);
    }

    for (const SkeletonChain& arc : arcCands) {
        if (arc.points.size() < 6)
            continue;
        const QPointF p0 = arc.points.first();
        const QPointF p1 = arc.points.last();
        const QPointF pMid = arc.points[arc.points.size() / 2];

        double bestScore = 1e9;
        std::array<QPointF, 3> bestMark{};
        bool found = false;

        for (const QPointF& v : vertices) {
            // Saltar vértices que ya tienen marca de 90°
            bool hasRA = false;
            for (const auto& ra : existingRightAngles) {
                if (ptDist(ra[1], v) < 10.0) {
                    hasRA = true;
                    break;
                }
            }
            if (hasRA)
                continue;

            const double r0 = ptDist(v, p0);
            const double r1 = ptDist(v, p1);
            const double rM = ptDist(v, pMid);
            const double avgR = (r0 + r1 + rM) / 3.0;
            if (avgR < 10.0 || avgR > 58.0)
                continue;
            if (std::abs(r0 - avgR) > avgR * 0.28 ||
                std::abs(r1 - avgR) > avgR * 0.28 ||
                std::abs(rM - avgR) > avgR * 0.30) {
                continue;
            }
            const QPointF u0 = (p0 - v) / std::max(1e-6, r0);
            const QPointF u1 = (p1 - v) / std::max(1e-6, r1);
            const double ang = angleBetweenDirs(u0, u1);
            if (ang < (18.0 * std::numbers::pi / 180.0) || ang > (162.0 * std::numbers::pi / 180.0))
                continue;

            // Verificar que ambos extremos del arco toquen sendos rayos salientes desde v
            bool hitRay0 = false, hitRay1 = false;
            QPointF dirRay0 = u0, dirRay1 = u1;
            for (const Seg2D& s : segs) {
                auto checkRay = [&](const QPointF& rayEnd) {
                    const double rl = ptDist(v, rayEnd);
                    if (rl < avgR * 1.05)
                        return;
                    const QPointF rd = (rayEnd - v) / rl;
                    if (!hitRay0 && angleBetweenDirs(rd, u0) <= (12.0 * std::numbers::pi / 180.0)) {
                        hitRay0 = true;
                        dirRay0 = rd;
                    } else if (!hitRay1 && angleBetweenDirs(rd, u1) <= (12.0 * std::numbers::pi / 180.0)) {
                        hitRay1 = true;
                        dirRay1 = rd;
                    }
                };
                if (ptDist(s.a, v) < 4.5)
                    checkRay(s.b);
                else if (ptDist(s.b, v) < 4.5)
                    checkRay(s.a);
                else {
                    double t = 0.0;
                    if (ptToSegDist(v, s.a, s.b, &t) < 4.5 && t > 0.05 && t < 0.95) {
                        checkRay(s.a);
                        checkRay(s.b);
                    }
                }
            }
            if (!hitRay0 || !hitRay1)
                continue;

            const double err = std::abs(r0 - avgR) + std::abs(r1 - avgR) + std::abs(rM - avgR);
            if (err < bestScore) {
                bestScore = err;
                bestMark = {v, v + dirRay0 * avgR, v + dirRay1 * avgR};
                found = true;
            }
        }
        if (found)
            out.push_back(bestMark);
    }
    return out;
}

struct InkAngleArc {
    std::array<QPointF, 3> mark; // {vértice, brazo0, brazo1} con radio de dibujo = 0.32 * brazo
    QVector<QPointF> arcPts;     // muestras del arco real (para color)
    double radius = 0.0;
};

// Detecta arcos de ángulo (α, θ, x) directamente sobre la tinta original desde cada vértice:
// para cada par de rayos consecutivos que salen de un vértice se busca soporte circular a radio r.
// A diferencia de detectAngleArcMarks (que depende de cadenas del esqueleto), funciona aunque una
// circunferencia cruce el arco por la mitad y aunque el ángulo sea agudo (arcos casi rectos).
QVector<InkAngleArc> detectVertexAngleArcsOnInk(const QVector<Seg2D>& segs,
                                                const std::vector<uint8_t>& rawInkMask,
                                                int W,
                                                int H,
                                                const QVector<std::array<QPointF, 3>>& existingRightAngles) {
    QVector<InkAngleArc> out;
    if (segs.size() < 2 || rawInkMask.size() != size_t(W) * size_t(H))
        return out;
    auto inkAt = [&](int x, int y) {
        return x >= 0 && x < W && y >= 0 && y < H && rawInkMask[size_t(y * W + x)] != 0;
    };
    auto inkNear = [&](const QPointF& p) {
        const int cx = qRound(p.x()), cy = qRound(p.y());
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (inkAt(cx + dx, cy + dy))
                    return true;
        return false;
    };

    // Vértices candidatos: extremos de segmentos + intersecciones entre segmentos
    QVector<QPointF> vertices;
    auto addV = [&](const QPointF& p) {
        for (const QPointF& v : vertices)
            if (ptDist(v, p) < 5.0)
                return;
        vertices.push_back(p);
    };
    for (const Seg2D& s : segs) {
        addV(s.a);
        addV(s.b);
    }
    for (int i = 0; i < segs.size(); ++i) {
        for (int j = i + 1; j < segs.size(); ++j) {
            const QPointF r = segs[i].b - segs[i].a;
            const QPointF q = segs[j].b - segs[j].a;
            const double den = r.x() * q.y() - r.y() * q.x();
            if (std::abs(den) < 1e-9)
                continue;
            const QPointF w = segs[j].a - segs[i].a;
            const double t = (w.x() * q.y() - w.y() * q.x()) / den;
            const double u = (w.x() * r.y() - w.y() * r.x()) / den;
            if (t > -0.02 && t < 1.02 && u > -0.02 && u < 1.02)
                addV(segs[i].a + r * t);
        }
    }

    constexpr double kPi = std::numbers::pi;
    for (const QPointF& v : vertices) {
        bool hasRA = false;
        for (const auto& ra : existingRightAngles) {
            if (ptDist(ra[1], v) < 10.0) {
                hasRA = true;
                break;
            }
        }
        if (hasRA)
            continue;

        struct Ray {
            double ang;
            double len;
            QPointF dir;
        };
        QVector<Ray> rays;
        auto addRay = [&](const QPointF& end) {
            const double l = ptDist(v, end);
            if (l < 14.0)
                return;
            const QPointF d = (end - v) / l;
            const double a = std::atan2(d.y(), d.x());
            for (Ray& r : rays) {
                if (angleBetweenDirs(r.dir, d) < (6.0 * kPi / 180.0)) {
                    if (l > r.len)
                        r = {a, l, d};
                    return;
                }
            }
            rays.push_back({a, l, d});
        };
        for (const Seg2D& s : segs) {
            if (ptDist(s.a, v) < 5.0)
                addRay(s.b);
            else if (ptDist(s.b, v) < 5.0)
                addRay(s.a);
            else {
                double t = 0.0;
                if (ptToSegDist(v, s.a, s.b, &t) < 4.0 && t > 0.03 && t < 0.97) {
                    addRay(s.a);
                    addRay(s.b);
                }
            }
        }
        if (rays.size() < 2)
            continue;
        std::sort(rays.begin(), rays.end(), [](const Ray& a, const Ray& b) { return a.ang < b.ang; });

        // Solo pares de rayos consecutivos (en orden angular): el arco no puede contener otro rayo
        for (int i = 0; i < rays.size(); ++i) {
            const Ray& r0 = rays[i];
            const Ray& r1 = rays[(i + 1) % rays.size()];
            if (rays.size() == 2 && i == 1)
                break;
            double sweep = r1.ang - r0.ang;
            if (sweep <= 0.0)
                sweep += 2.0 * kPi;
            if (sweep < (15.0 * kPi / 180.0) || sweep > (165.0 * kPi / 180.0))
                continue;

            const double rMin = 9.0;
            const double rMax = std::min({0.8 * std::min(r0.len, r1.len), 0.22 * double(std::max(W, H)), 160.0});
            if (rMax < rMin + 2.0)
                continue;

            auto coverageAt = [&](double r, QVector<QPointF>* pts) -> double {
                const double margin = std::max(std::asin(std::min(1.0, 4.5 / r)), 0.08 * sweep);
                if (margin > 0.34 * sweep)
                    return 0.0;
                const double span = sweep - 2.0 * margin;
                const int n = std::max(10, int(std::ceil(span * r / 1.5)));
                int hits = 0;
                for (int k = 0; k <= n; ++k) {
                    const double a = r0.ang + margin + span * double(k) / double(n);
                    const QPointF p = v + r * QPointF(std::cos(a), std::sin(a));
                    if (inkNear(p)) {
                        ++hits;
                        if (pts)
                            pts->push_back(p);
                    }
                }
                return double(hits) / double(n + 1);
            };

            double bestR = 0.0, bestCov = 0.0;
            for (double r = rMin; r <= rMax; r += 1.0) {
                const double cov = coverageAt(r, nullptr);
                if (cov > bestCov + 1e-9) {
                    bestCov = cov;
                    bestR = r;
                }
            }
            if (bestCov < 0.86)
                continue;
            // Refinar al centro de la banda de tinta (radios contiguos con cobertura alta)
            double rLo = bestR, rHi = bestR;
            while (rLo - 1.0 >= rMin && coverageAt(rLo - 1.0, nullptr) >= 0.86)
                rLo -= 1.0;
            while (rHi + 1.0 <= rMax && coverageAt(rHi + 1.0, nullptr) >= 0.86)
                rHi += 1.0;
            // Banda demasiado ancha = mancha/relleno, no un arco trazado
            if (rHi - rLo > 7.0)
                continue;
            const double rFinal = 0.5 * (rLo + rHi);
            // Contraste: justo dentro y fuera del arco debe haber poco soporte
            const double inner = coverageAt(rLo - 4.0, nullptr);
            const double outer = coverageAt(rHi + 4.0, nullptr);
            if (inner > 0.55 || outer > 0.55)
                continue;

            InkAngleArc hit;
            hit.radius = rFinal;
            coverageAt(rFinal, &hit.arcPts);
            const double arm = rFinal / 0.32;
            hit.mark = {v, v + r0.dir * arm, v + r1.dir * arm};
            out.push_back(hit);
        }
    }
    return out;
}

// Extrae un punto semilla interior por cada componente conexa de shadedCoreMask.
QVector<QPointF> extractShadedSeedPoints(const std::vector<uint8_t>& coreMask, int W, int H) {
    QVector<QPointF> seeds;
    if (coreMask.size() != size_t(W) * size_t(H))
        return seeds;
    std::vector<uint8_t> vis(coreMask.size(), 0);
    static constexpr int dx4[4] = {-1, 1, 0, 0};
    static constexpr int dy4[4] = {0, 0, -1, 1};
    std::queue<int> q;
    std::vector<int> comp;
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const int idx = y * W + x;
            if (!coreMask[size_t(idx)] || vis[size_t(idx)])
                continue;
            comp.clear();
            vis[size_t(idx)] = 1;
            q.push(idx);
            double sx = 0.0, sy = 0.0;
            while (!q.empty()) {
                const int cur = q.front();
                q.pop();
                comp.push_back(cur);
                const int cx = cur % W;
                const int cy = cur / W;
                sx += double(cx);
                sy += double(cy);
                for (int k = 0; k < 4; ++k) {
                    const int nx = cx + dx4[k];
                    const int ny = cy + dy4[k];
                    if (nx >= 0 && nx < W && ny >= 0 && ny < H) {
                        const int nidx = ny * W + nx;
                        if (coreMask[size_t(nidx)] && !vis[size_t(nidx)]) {
                            vis[size_t(nidx)] = 1;
                            q.push(nidx);
                        }
                    }
                }
            }
            if (comp.size() < 400)
                continue;
            const QPointF centroid(sx / double(comp.size()), sy / double(comp.size()));
            const int cx = std::clamp(qRound(centroid.x()), 0, W - 1);
            const int cy = std::clamp(qRound(centroid.y()), 0, H - 1);
            if (coreMask[size_t(cy * W + cx)]) {
                seeds.push_back(centroid);
            } else {
                // Elegir píxel interior más cercano al centroide (para regiones cóncavas/anillos)
                double bestD = 1e18;
                QPointF bestP = centroid;
                for (int cIdx : comp) {
                    const QPointF p(cIdx % W, cIdx / W);
                    const double d = ptDist(p, centroid);
                    if (d < bestD) {
                        bestD = d;
                        bestP = p;
                    }
                }
                seeds.push_back(bestP);
            }
        }
    }
    return seeds;
}

} // namespace

namespace {

VectorizeResult vectorizeGeometryInternal(const QImage& image,
                                          const QRectF& targetRect,
                                          const VectorizeOptions& options,
                                          bool allowIslandSplit) {
    QElapsedTimer timer;
    timer.start();

    VectorizeResult result;
    if (image.isNull() || targetRect.width() <= 1.0 || targetRect.height() <= 1.0)
        return result;

    // 1) Normalizar resolución de trabajo:
    //    - Encoge fotos grandes (>800 px) para velocidad (<40 ms).
    //    - En recortes aislados (!allowIslandSplit) sube el mínimo a 560 px (hasta 3.0×) para
    //      preservar puntas de flecha, cuadraditos 90° y arcos de ángulo con máxima nitidez.
    QImage work = image;
    constexpr int kMaxWorkDim = 800;
    const int kMinWorkDim = 480;
    const int kUpscaleTrigger = 440;
    const double kMaxUpScale = 2.5;
    bool wasUpscaled = false;
    const int maxSide = std::max(work.width(), work.height());
    if (maxSide > kMaxWorkDim) {
        work = work.scaled(kMaxWorkDim, kMaxWorkDim, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    } else if (maxSide < kUpscaleTrigger && maxSide >= 48) {
        const double upScale = std::min(kMaxUpScale, double(kMinWorkDim) / double(maxSide));
        work = work.scaled(std::max(1, qRound(work.width() * upScale)),
                           std::max(1, qRound(work.height() * upScale)),
                           Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        wasUpscaled = true;
    }
    QImage gray = work.convertToFormat(QImage::Format_Grayscale8);
    if (wasUpscaled && gray.width() >= 4 && gray.height() >= 4) {
        // Unsharp mask 3x3 ligero para devolver nitidez a capturas comprimidas/borrosas
        QImage sharp = gray.copy();
        const int gw = gray.width();
        const int gh = gray.height();
        for (int y = 1; y < gh - 1; ++y) {
            const uchar* r0 = gray.constScanLine(y - 1);
            const uchar* r1 = gray.constScanLine(y);
            const uchar* r2 = gray.constScanLine(y + 1);
            uchar* dst = sharp.scanLine(y);
            for (int x = 1; x < gw - 1; ++x) {
                const int avg = (r0[x - 1] + r0[x] + r0[x + 1] +
                                 r1[x - 1] + r1[x] + r1[x + 1] +
                                 r2[x - 1] + r2[x] + r2[x + 1]) / 9;
                const int v = qRound(1.45 * double(r1[x]) - 0.45 * double(avg));
                dst[x] = uchar(std::clamp(v, 0, 255));
            }
        }
        gray = std::move(sharp);
    }
    const QImage rgbWork = work.convertToFormat(QImage::Format_RGB32);

    int W = 0, H = 0;
    bool isLightBg = true;
    int fgThresh = 48;
    std::vector<uint8_t> mask = buildForegroundMask(gray, rgbWork, W, H, isLightBg, fgThresh);
    if (mask.empty())
        return result;

    // 2) Suprimir muros gruesos achurados/sombreados y separar figuras geométricas de texto/ruido
    const std::vector<uint8_t> rawInkMask = mask;
    std::vector<uint8_t> shadedCoreMask;
    std::vector<uint8_t> shadedZone;
    buildShadedRegionMasks(gray, isLightBg, fgThresh, shadedCoreMask, shadedZone);
    for (size_t i = 0; i < mask.size(); ++i) {
        if (shadedZone[i])
            mask[i] = 0;
    }

    QVector<Seg2D> dashedSegs;
    QVector<WorkLabelBox> workLabels;
    QVector<QRect> workIslands;
    const QRect diagRoi = filterGeometryComponents(
        mask, W, H, rgbWork, options.darkCanvas, shadedZone, dashedSegs, &workLabels, &workIslands);

    const double origScaleX = double(image.width()) / double(W);
    const double origScaleY = double(image.height()) / double(H);

    // 2b) Si la hoja contiene >= 2 islas de figura separadas (p. ej. 2 ejercicios en la misma captura),
    //     vectorizar cada isla de forma independiente para que cada una tenga su propio snapRadius,
    //     diagRoiLen y precisión geométrica/de etiquetas sin contaminar a las demás.
    if (allowIslandSplit && workIslands.size() >= 2) {
        const QRect imgBounds = image.rect();
        QVector<QRect> coreRects;
        coreRects.reserve(workIslands.size());
        for (const QRect& isl : workIslands) {
            const int x0 = int(std::floor(isl.left() * origScaleX));
            const int y0 = int(std::floor(isl.top() * origScaleY));
            const int x1 = int(std::ceil((isl.right() + 1) * origScaleX)) - 1;
            const int y1 = int(std::ceil((isl.bottom() + 1) * origScaleY)) - 1;
            coreRects.push_back(QRect(QPoint(x0, y0), QPoint(x1, y1)).intersected(imgBounds));
        }

        const double worldScaleX = targetRect.width() / double(image.width());
        const double worldScaleY = targetRect.height() / double(image.height());

        for (int i = 0; i < coreRects.size(); ++i) {
            const QRect& core = coreRects[i];
            if (core.width() < 4 || core.height() < 4)
                continue;
            const int pad = std::max(14, int(0.08 * double(std::min(core.width(), core.height()))));
            QRect cropPx = core.adjusted(-pad, -pad, pad, pad).intersected(imgBounds);

            // Evitar solapar el núcleo de otra isla
            for (int j = 0; j < coreRects.size(); ++j) {
                if (j == i || !cropPx.intersects(coreRects[j]))
                    continue;
                const QRect& other = coreRects[j];
                if (core.bottom() < other.top())
                    cropPx.setBottom(std::min(cropPx.bottom(), other.top() - 1));
                else if (core.top() > other.bottom())
                    cropPx.setTop(std::max(cropPx.top(), other.bottom() + 1));
                else if (core.right() < other.left())
                    cropPx.setRight(std::min(cropPx.right(), other.left() - 1));
                else if (core.left() > other.right())
                    cropPx.setLeft(std::max(cropPx.left(), other.right() + 1));
            }
            if (cropPx.width() < 4 || cropPx.height() < 4)
                continue;

            const QRectF subTargetRect(targetRect.left() + cropPx.left() * worldScaleX,
                                       targetRect.top() + cropPx.top() * worldScaleY,
                                       cropPx.width() * worldScaleX,
                                       cropPx.height() * worldScaleY);
            VectorizeResult subRes =
                vectorizeGeometryInternal(image.copy(cropPx), subTargetRect, options, /*allowIslandSplit=*/false);

            result.shapes += subRes.shapes;
            const QPointF offset(double(cropPx.left()), double(cropPx.top()));
            const QRectF shiftedDiag = subRes.detectedDiagramRect.isEmpty()
                                           ? QRectF(core)
                                           : subRes.detectedDiagramRect.translated(offset);
            result.detectedDiagramRects.push_back(shiftedDiag);
            result.detectedDiagramRect = result.detectedDiagramRect.isEmpty()
                                             ? shiftedDiag
                                             : result.detectedDiagramRect.united(shiftedDiag);
            for (const QRectF& tr : subRes.textLabelRegions)
                result.textLabelRegions.push_back(tr.translated(offset));
            for (VectorizeLabelRegion& lr : subRes.labelRegions) {
                lr.rectPx.translate(offset);
                result.labelRegions.push_back(std::move(lr));
            }
        }
        result.elapsedMs = timer.elapsed();
        return result;
    }

    result.detectedDiagramRects.reserve(workIslands.size());
    for (const QRect& isl : workIslands) {
        result.detectedDiagramRects.push_back(QRectF(isl.left() * origScaleX, isl.top() * origScaleY,
                                                     isl.width() * origScaleX, isl.height() * origScaleY));
    }
    result.textLabelRegions.reserve(workLabels.size());
    for (const WorkLabelBox& lb : workLabels) {
        result.textLabelRegions.push_back(QRectF(lb.rect.left() * origScaleX, lb.rect.top() * origScaleY,
                                                 lb.rect.width() * origScaleX, lb.rect.height() * origScaleY));
    }

    if (diagRoi.isEmpty()) {
        result.elapsedMs = timer.elapsed();
        return result;
    }

    result.detectedDiagramRect = QRectF(diagRoi.left() * origScaleX, diagRoi.top() * origScaleY,
                                        diagRoi.width() * origScaleX, diagRoi.height() * origScaleY);

    // 3) Esqueletizar la máscara geométrica limpia conservando rawInkMask para extensión/marcas
    zhangSuenThinning(mask, W, H, diagRoi);
    pruneSkeletonSpurs(mask, W, H, diagRoi);

    const QColor ink = options.inkColor.isValid() ? options.inkColor : QColor(QStringLiteral("#f8fafc"));
    const double strokeW = std::clamp(options.strokeSize, 1.5, 6.0);
    const double diagRoiLen = std::hypot(double(diagRoi.width()), double(diagRoi.height()));

    // 3b) Etapa «Circle-First»: detectar 1 o múltiples circunferencias globalmente ANTES de partir
    // el esqueleto en cadenas (resuelve tangentes, secantes y múltiples circunferencias cruzadas)
    // y sustraer quirúrgicamente solo sus píxeles del esqueleto.
    QVector<CircleRecord> circleRecs = extractCirclesFirstFromSkeleton(
        mask, W, H, diagRoi, rgbWork, rawInkMask, ink, options.preserveColors, options.darkCanvas);

    // 4) Extraer cadenas del esqueleto restante (ya limpio de circunferencias completas)
    const QVector<SkeletonChain> chains = extractSkeletonChains(mask, W, H, diagRoi);

    const double minDim = double(std::min(W, H));
    const double dpEps = std::clamp(0.008 * minDim, 2.6, 5.2);

    QVector<Seg2D> rawSegs;
    QVector<EllipseRecord> ellipseRecs;
    QVector<SkeletonChain> angleArcCands;

    const double mapX = targetRect.width() / double(W);
    const double mapY = targetRect.height() / double(H);
    auto toWorld = [&](const QPointF& p) {
        return QPointF(targetRect.left() + p.x() * mapX, targetRect.top() + p.y() * mapY);
    };

    auto colorForPoints = [&](const QVector<QPointF>& pts) -> QColor {
        if (!options.preserveColors || rgbWork.isNull())
            return ink;
        QVector<QPointF> sub;
        const int step = std::max<int>(1, pts.size() / 16);
        for (int i = 0; i < pts.size(); i += step)
            sub.push_back(pts[i]);
        return sampleSemanticInkColor(rgbWork, rawInkMask, sub, ink, options.darkCanvas);
    };

    auto colorForSegment = [&](const QPointF& a, const QPointF& b) -> QColor {
        if (!options.preserveColors || rgbWork.isNull())
            return ink;
        QVector<QPointF> sub;
        constexpr int kN = 9;
        sub.reserve(kN);
        for (int k = 1; k <= kN; ++k)
            sub.push_back(a + (b - a) * (double(k) / double(kN + 1)));
        return sampleSemanticInkColor(rgbWork, rawInkMask, sub, ink, options.darkCanvas);
    };

    for (const SkeletonChain& ch : chains) {
        // Evaluar si es círculo, elipse o arco limpio
        double maxChordDev = 0.0;
        if (ch.points.size() >= 3) {
            for (const QPointF& p : ch.points)
                maxChordDev = std::max(maxChordDev, ptToSegDist(p, ch.points.first(), ch.points.last()));
        }
        const double chordLen = ptDist(ch.points.first(), ch.points.last());

        bool matchedCurve = false;
        if (ch.points.size() >= 14 && (ch.closedLoop || maxChordDev > std::max(4.5, 0.065 * chordLen))) {
            const CircleFit fit = fitCircleKasa(ch.points, ch.closedLoop);
            bool hasSharpPolyCorners = false;
            if (fit.valid && fit.radius <= double(std::max(W, H)) * 0.95) {
                bool isFullCircle = (ch.closedLoop || fit.spanRad >= 5.2) &&
                                    fit.rmsError < std::max(2.2, 0.032 * fit.radius) &&
                                    fit.maxError < std::max(5.5, 0.075 * fit.radius);
                bool consistentArcSide = false;
                if (!isFullCircle && !ch.closedLoop && ch.points.size() >= 22 &&
                    chordLen >= std::max(44.0, diagRoiLen * 0.18) &&
                    maxChordDev >= chordLen * 0.14) {
                    const QPointF p0 = ch.points.first();
                    const QPointF d = ch.points.last() - p0;
                    int posCnt = 0, negCnt = 0;
                    for (int k = 2; k + 2 < ch.points.size(); ++k) {
                        const double cross = (ch.points[k].x() - p0.x()) * d.y() -
                                             (ch.points[k].y() - p0.y()) * d.x();
                        const double signedDist = cross / std::max(1.0, chordLen);
                        if (signedDist > 1.5)
                            ++posCnt;
                        else if (signedDist < -1.5)
                            ++negCnt;
                    }
                    const int total = posCnt + negCnt;
                    if (total >= 10 && double(std::max(posCnt, negCnt)) / double(total) >= 0.85)
                        consistentArcSide = true;
                }
                bool isArc = consistentArcSide &&
                             fit.spanRad >= (60.0 * std::numbers::pi / 180.0) &&
                             fit.spanRad <= (310.0 * std::numbers::pi / 180.0) &&
                             fit.rmsError < std::max(1.4, 0.020 * fit.radius) &&
                             fit.maxError < std::max(3.2, 0.045 * fit.radius);

                // Guardia anti-falso-círculo: prohibir círculo/arco si la cadena tiene esquinas poligonales claras
                if (isFullCircle || isArc) {
                    const double cornerEps = std::clamp(0.05 * fit.radius * 2.0, 2.8, 12.0);
                    const QVector<QPointF> poly = simplifyPolyline(ch.points, cornerEps, ch.closedLoop);
                    if (poly.size() >= 3 && poly.size() <= 7) {
                        double sumPolyErr = 0.0;
                        const int edgeCount = ch.closedLoop ? poly.size() : (poly.size() - 1);
                        for (const QPointF& pt : ch.points) {
                            double bestD = 1e9;
                            for (int ei = 0; ei < edgeCount; ++ei) {
                                bestD = std::min(bestD, ptToSegDist(pt, poly[ei], poly[(ei + 1) % poly.size()]));
                            }
                            sumPolyErr += bestD;
                        }
                        const double meanPolyErr = sumPolyErr / double(ch.points.size());
                        int sharpCorners = 0;
                        const int vStart = ch.closedLoop ? 0 : 1;
                        const int vEnd = ch.closedLoop ? poly.size() : (poly.size() - 1);
                        for (int vi = vStart; vi < vEnd; ++vi) {
                            const QPointF prev = poly[(vi - 1 + poly.size()) % poly.size()];
                            const QPointF cur = poly[vi];
                            const QPointF next = poly[(vi + 1) % poly.size()];
                            if (ptDist(prev, cur) >= 12.0 && ptDist(cur, next) >= 12.0
                                && angleBetweenDirs(cur - prev, next - cur) >= (38.0 * std::numbers::pi / 180.0)) {
                                ++sharpCorners;
                            }
                        }
                        if (sharpCorners >= 2 && meanPolyErr <= std::max(2.6, fit.rmsError * 1.6)) {
                            isFullCircle = false;
                            isArc = false;
                            hasSharpPolyCorners = true;
                        }
                    }
                }
                if (isFullCircle) {
                    CircleRecord rec;
                    rec.center = fit.center;
                    rec.radius = fit.radius;
                    rec.isArc = false;
                    rec.color = colorForPoints(ch.points);
                    circleRecs.push_back(rec);
                    matchedCurve = true;
                } else if (isArc) {
                    CircleRecord rec;
                    rec.center = fit.center;
                    rec.radius = fit.radius;
                    rec.isArc = true;
                    rec.p1 = ch.points.first();
                    rec.p2 = ch.points.last();
                    rec.color = colorForPoints(ch.points);
                    circleRecs.push_back(rec);
                    matchedCurve = true;
                }
            }
            // Si no fue círculo ni polígono con esquinas agudas, probar Elipse en lazos cerrados ovalados
            if (!matchedCurve && options.detectEllipses && ch.closedLoop && !hasSharpPolyCorners) {
                const EllipseFit efit = fitAxisAlignedEllipse(ch.points, true);
                if (efit.valid) {
                    // Verificar que no sea un rectángulo redondeado con 4 esquinas rectas
                    const QVector<QPointF> poly = simplifyPolyline(ch.points, std::clamp(0.08 * std::min(efit.rx, efit.ry), 3.0, 10.0), true);
                    int sharp = 0;
                    if (poly.size() >= 3 && poly.size() <= 6) {
                        for (int vi = 0; vi < poly.size(); ++vi) {
                            const QPointF prev = poly[(vi - 1 + poly.size()) % poly.size()];
                            const QPointF cur = poly[vi];
                            const QPointF next = poly[(vi + 1) % poly.size()];
                            if (ptDist(prev, cur) >= 14.0 && ptDist(cur, next) >= 14.0
                                && angleBetweenDirs(cur - prev, next - cur) >= (50.0 * std::numbers::pi / 180.0)) {
                                ++sharp;
                            }
                        }
                    }
                    if (sharp < 3) {
                        ellipseRecs.push_back({efit.center, efit.rx, efit.ry, colorForPoints(ch.points)});
                        matchedCurve = true;
                    }
                }
            }
        }

        if (matchedCurve)
            continue;

        // Guardar pequeños arquitos curvos de ángulo (α, θ) para promoverlos a AngleMarker si corresponden
        if (!ch.closedLoop && chordLen < diagRoiLen * 0.16 && chordLen > 6.0 &&
            maxChordDev / chordLen > 0.12) {
            if (options.detectAngleArcs && ch.points.size() >= 6)
                angleArcCands.push_back(ch);
            continue;
        }

        // Polilínea -> ajuste sub-píxel por PCA -> segmentos rectos
        QVector<QPointF> poly = simplifyPolyline(ch.points, dpEps, ch.closedLoop);
        if (poly.size() < 2)
            continue;
        refinePolylineSubpixel(ch.points, poly, ch.closedLoop);
        for (int i = 0; i + 1 < poly.size(); ++i)
            rawSegs.push_back({poly[i], poly[i + 1], LinePattern::Solid, LineEnding::None, {}});
        if (ch.closedLoop && poly.size() >= 3)
            rawSegs.push_back({poly.last(), poly.first(), LinePattern::Solid, LineEnding::None, {}});
    }

    // 5) Extender cada segmento sólido siguiendo la tinta real + inyectar segmentos punteados + limpieza geométrica
    extendSegmentsAlongInk(rawSegs, rawInkMask, shadedCoreMask, W, H);
    rawSegs += dashedSegs;
    const double diagramDiag = std::hypot(double(diagRoi.width()), double(diagRoi.height()));
    const double snapRadius = std::clamp(0.020 * minDim, 7.0, 15.0);
    cleanAndSnapSegments(rawSegs, snapRadius, diagramDiag, rawInkMask, W, H);
    refineVerticesByAnalyticalIntersection(rawSegs, rawInkMask, W, H, snapRadius);

    // Muestrear color semántico de cada segmento antes de enderezar (sobre coordenadas originales de work)
    for (Seg2D& s : rawSegs)
        s.color = colorForSegment(s.a, s.b);

    // 5a) Fusionar arcos concéntricos en espacio de trabajo + imán Círculo ↔ Segmento
    circleRecs = mergeConcentricArcsInWorkSpace(circleRecs);
    snapSegmentsToCircles(rawSegs, circleRecs, snapRadius * 0.85);

    // 5b) Detectar puntas de flecha y marcas reales de ángulo recto (90°) sobre la tinta original antes de enderezar
    if (options.detectArrows)
        detectSegmentArrowheads(rawSegs, circleRecs, rawInkMask, W, H);

    QVector<std::array<QPointF, 3>> rightAngleMarks;
    QVector<double> rightAngleSides;
    if (options.detectRightAngles) {
        rightAngleMarks = detectRightAngleMarks(rawSegs, rawInkMask, W, H, &rightAngleSides);
        // Eliminar segmentos residuales cortos dentro de cada cuadradito de 90° detectado (hueco o sólido)
        // para que un □ grande jamás se convierta en aristas estructurales / rombo sobre la etiqueta.
        for (int mi = 0; mi < rightAngleMarks.size() && mi < rightAngleSides.size(); ++mi) {
            const double side = rightAngleSides[mi];
            if (side <= 0.0)
                continue;
            const QPointF v = rightAngleMarks[mi][1];
            const QPointF d1 = rightAngleMarks[mi][0] - v;
            const QPointF d2 = rightAngleMarks[mi][2] - v;
            const double l1 = std::hypot(d1.x(), d1.y());
            const double l2 = std::hypot(d2.x(), d2.y());
            if (l1 < 1e-6 || l2 < 1e-6)
                continue;
            const QPointF u1 = d1 / l1;
            const QPointF u2 = d2 / l2;
            const double maxRemLen = side * 1.55;
            const double boxMax = std::max(side * 1.15, side + 3.5);
            for (int si = rawSegs.size() - 1; si >= 0; --si) {
                const double slen = ptDist(rawSegs[si].a, rawSegs[si].b);
                if (slen > maxRemLen)
                    continue;
                const QPointF mid = 0.5 * (rawSegs[si].a + rawSegs[si].b) - v;
                const double c1 = mid.x() * u1.x() + mid.y() * u1.y();
                const double c2 = mid.x() * u2.x() + mid.y() * u2.y();
                if (c1 >= -3.0 && c1 <= boxMax && c2 >= -3.0 && c2 <= boxMax)
                    rawSegs.removeAt(si);
            }
        }
    }

    // 5b') Arcos de ángulo detectados directamente sobre la tinta desde cada vértice (robusto a
    // circunferencias que los cruzan y a ángulos agudos). Elimina cuerdas falsas que el esqueleto
    // haya dejado sobre el propio arco.
    QVector<InkAngleArc> inkAngleArcs;
    QVector<QColor> inkAngleArcColors;
    if (options.detectAngleArcs) {
        inkAngleArcs = detectVertexAngleArcsOnInk(rawSegs, rawInkMask, W, H, rightAngleMarks);
        for (const InkAngleArc& arc : inkAngleArcs) {
            inkAngleArcColors.push_back(colorForPoints(arc.arcPts));
            const QPointF v = arc.mark[0];
            const double tol = std::max(5.0, 0.12 * arc.radius);
            for (int i = rawSegs.size() - 1; i >= 0; --i) {
                const double da = ptDist(rawSegs[i].a, v);
                const double db = ptDist(rawSegs[i].b, v);
                if (std::abs(da - arc.radius) <= tol && std::abs(db - arc.radius) <= tol)
                    rawSegs.removeAt(i);
            }
        }
    }

    // Extraer puntos semilla interiores de regiones sombreadas antes de enderezar
    QVector<QPointF> shadedSeeds;
    if (options.detectShadedRegions)
        shadedSeeds = extractShadedSeedPoints(shadedCoreMask, W, H);

    // 5c) Enderezado automático general (corrige fotos tomadas ligeramente chuecas <= ±8.5°)
    const double skewRad = estimateDeskewAngleRad(rawSegs);
    if (std::abs(skewRad) > 1e-4) {
        const QPointF pivot(diagRoi.center().x(), diagRoi.center().y());
        const double cosA = std::cos(-skewRad);
        const double sinA = std::sin(-skewRad);
        for (Seg2D& s : rawSegs) {
            s.a = rotatePointAround(s.a, pivot, cosA, sinA);
            s.b = rotatePointAround(s.b, pivot, cosA, sinA);
        }
        for (auto& m : rightAngleMarks) {
            m[0] = rotatePointAround(m[0], pivot, cosA, sinA);
            m[1] = rotatePointAround(m[1], pivot, cosA, sinA);
            m[2] = rotatePointAround(m[2], pivot, cosA, sinA);
        }
        for (CircleRecord& cr : circleRecs) {
            cr.center = rotatePointAround(cr.center, pivot, cosA, sinA);
            if (cr.isArc) {
                cr.p1 = rotatePointAround(cr.p1, pivot, cosA, sinA);
                cr.p2 = rotatePointAround(cr.p2, pivot, cosA, sinA);
            }
        }
        for (EllipseRecord& er : ellipseRecs)
            er.center = rotatePointAround(er.center, pivot, cosA, sinA);
        for (InkAngleArc& arc : inkAngleArcs) {
            for (QPointF& pt : arc.mark)
                pt = rotatePointAround(pt, pivot, cosA, sinA);
        }
        for (SkeletonChain& ac : angleArcCands) {
            for (QPointF& pt : ac.points)
                pt = rotatePointAround(pt, pivot, cosA, sinA);
        }
        for (QPointF& sd : shadedSeeds)
            sd = rotatePointAround(sd, pivot, cosA, sinA);
    }

    // 5d) Regularización ortogonal (±3.5°), paralelismo suave (±2.2°), re-anclaje a círculos y embellecimiento global
    regularizeNearOrthogonalSegments(rawSegs);
    regularizeNearParallelSegments(rawSegs);
    snapSegmentsToCircles(rawSegs, circleRecs, 4.5);
    beautifyGeometryConstraints(rawSegs, circleRecs, rightAngleMarks);

    // 5e) Rescatar arcos de ángulo (α, θ) ya con los segmentos enderezados
    QVector<std::array<QPointF, 3>> angleArcMarks;
    if (options.detectAngleArcs && !angleArcCands.isEmpty())
        angleArcMarks = detectAngleArcMarks(angleArcCands, rawSegs, rightAngleMarks);
    // Las marcas por esqueleto usan radio de dibujo 0.32 × brazo: escalar brazos para respetar el radio real
    // y descartar las que duplican un arco ya detectado sobre la tinta.
    QVector<QColor> angleArcColors;
    for (int i = angleArcMarks.size() - 1; i >= 0; --i) {
        auto& m = angleArcMarks[i];
        bool dup = false;
        for (const InkAngleArc& arc : inkAngleArcs) {
            if (ptDist(arc.mark[0], m[0]) < 8.0) {
                dup = true;
                break;
            }
        }
        if (dup) {
            angleArcMarks.removeAt(i);
            continue;
        }
        m[1] = m[0] + (m[1] - m[0]) / 0.32;
        m[2] = m[0] + (m[2] - m[0]) / 0.32;
    }
    angleArcColors.fill(ink, angleArcMarks.size());
    for (int i = 0; i < inkAngleArcs.size(); ++i) {
        angleArcMarks.push_back(inkAngleArcs[i].mark);
        angleArcColors.push_back(inkAngleArcColors[i]);
    }

    // Ordenar segmentos de mayor a menor longitud para que los polígonos exteriores/principales
    // se promuevan primero y las cevianas/segmentos internos se enlacen encima con attachNewShape.
    std::sort(rawSegs.begin(), rawSegs.end(), [](const Seg2D& a, const Seg2D& b) {
        return ptDist(a.a, a.b) > ptDist(b.a, b.b);
    });

    // 6) Promoción de polígonos (Rectángulo, Triángulo, Cuadriláteros y Polígonos 5..6 lados)
    std::vector<bool> used(size_t(rawSegs.size()), false);

    auto pickCycleColor = [&](const QVector<int>& edgeIdxs) -> QColor {
        for (int idx : edgeIdxs) {
            if (rawSegs[idx].color.isValid() && rawSegs[idx].color != ink)
                return rawSegs[idx].color;
        }
        return ink;
    };

    if (options.promotePolygons && rawSegs.size() >= 3) {
        QVector<QPointF> verts;
        auto vertIndex = [&](const QPointF& p) -> int {
            for (int i = 0; i < verts.size(); ++i) {
                if (ptDist(verts[i], p) < 2.5)
                    return i;
            }
            verts.push_back(p);
            return int(verts.size()) - 1;
        };
        QVector<QPair<int, int>> edges;
        edges.reserve(rawSegs.size());
        for (const Seg2D& s : rawSegs)
            edges.push_back({vertIndex(s.a), vertIndex(s.b)});

        auto isSolidPlainEdge = [&](int idx) -> bool {
            return !used[size_t(idx)] && rawSegs[idx].pattern == LinePattern::Solid
                && rawSegs[idx].ending == LineEnding::None;
        };

        auto findUnusedEdge = [&](int u, int v) -> int {
            for (int i = 0; i < edges.size(); ++i) {
                if (!isSolidPlainEdge(i))
                    continue;
                if ((edges[i].first == u && edges[i].second == v) ||
                    (edges[i].first == v && edges[i].second == u))
                    return i;
            }
            return -1;
        };

        auto polygonArea = [&](const QVector<QPointF>& pts) -> double {
            double a = 0.0;
            for (int i = 0; i < pts.size(); ++i) {
                const QPointF& p = pts[i];
                const QPointF& q = pts[(i + 1) % pts.size()];
                a += p.x() * q.y() - q.x() * p.y();
            }
            return 0.5 * std::abs(a);
        };

        auto isConvexNonDegenerate = [&](const QVector<QPointF>& pts) -> bool {
            if (pts.size() < 4)
                return false;
            double sign = 0.0;
            for (int i = 0; i < pts.size(); ++i) {
                const QPointF a = pts[i];
                const QPointF b = pts[(i + 1) % pts.size()];
                const QPointF c = pts[(i + 2) % pts.size()];
                const QPointF e1 = b - a;
                const QPointF e2 = c - b;
                const double l1 = std::hypot(e1.x(), e1.y());
                const double l2 = std::hypot(e2.x(), e2.y());
                if (l1 < 14.0 || l2 < 14.0)
                    return false;
                const double cross = e1.x() * e2.y() - e1.y() * e2.x();
                if (std::abs(cross) / (l1 * l2) < 0.14)
                    return false; // casi colineal
                if (sign == 0.0)
                    sign = (cross > 0.0) ? 1.0 : -1.0;
                else if (cross * sign < 0.0)
                    return false;
            }
            return true;
        };

        // 6a) Promover rectángulos alineados a ejes (4 ciclos sólidos con ángulos ~90°)
        for (int e0 = 0; e0 < edges.size(); ++e0) {
            if (!isSolidPlainEdge(e0))
                continue;
            const int v0 = edges[e0].first;
            const int v1 = edges[e0].second;
            for (int e1 = e0 + 1; e1 < edges.size(); ++e1) {
                if (!isSolidPlainEdge(e1))
                    continue;
                int v2 = -1;
                if (edges[e1].first == v1 && edges[e1].second != v0)
                    v2 = edges[e1].second;
                else if (edges[e1].second == v1 && edges[e1].first != v0)
                    v2 = edges[e1].first;
                if (v2 < 0)
                    continue;
                for (int e2 = 0; e2 < edges.size(); ++e2) {
                    if (e2 == e0 || e2 == e1 || !isSolidPlainEdge(e2))
                        continue;
                    int v3 = -1;
                    if (edges[e2].first == v2 && edges[e2].second != v1 && edges[e2].second != v0)
                        v3 = edges[e2].second;
                    else if (edges[e2].second == v2 && edges[e2].first != v1 && edges[e2].first != v0)
                        v3 = edges[e2].first;
                    if (v3 < 0)
                        continue;
                    const int e3 = findUnusedEdge(v3, v0);
                    if (e3 < 0 || e3 == e0 || e3 == e1 || e3 == e2)
                        continue;

                    const QPointF p0 = verts[v0], p1 = verts[v1], p2 = verts[v2], p3 = verts[v3];
                    const double ang0 = angleBetweenDirs(p1 - p0, p3 - p0);
                    const double ang1 = angleBetweenDirs(p2 - p1, p0 - p1);
                    const double ang2 = angleBetweenDirs(p3 - p2, p1 - p2);
                    const double halfPi = std::numbers::pi * 0.5;
                    constexpr double tol = 8.0 * std::numbers::pi / 180.0;
                    const bool rightCorners = std::abs(ang0 - halfPi) < tol &&
                                              std::abs(ang1 - halfPi) < tol &&
                                              std::abs(ang2 - halfPi) < tol;
                    const double d0x = std::abs(p1.x() - p0.x());
                    const double d0y = std::abs(p1.y() - p0.y());
                    const bool axisAligned = (d0x < 4.0 || d0y < 4.0);
                    if (rightCorners && axisAligned) {
                        const double minX = std::min({p0.x(), p1.x(), p2.x(), p3.x()});
                        const double maxX = std::max({p0.x(), p1.x(), p2.x(), p3.x()});
                        const double minY = std::min({p0.y(), p1.y(), p2.y(), p3.y()});
                        const double maxY = std::max({p0.y(), p1.y(), p2.y(), p3.y()});
                        if (maxX - minX >= 22.0 && maxY - minY >= 22.0) {
                            ShapeItem rect;
                            rect.id = newId();
                            rect.kind = ShapeKind::Rectangle;
                            rect.color = pickCycleColor({e0, e1, e2, e3});
                            rect.size = strokeW;
                            rect.closed = true;
                            rect.vertices = {toWorld(QPointF(minX, minY)), toWorld(QPointF(maxX, maxY))};
                            rect.bounds = computeShapeBounds(rect);
                            result.shapes.push_back(rect);
                            used[size_t(e0)] = used[size_t(e1)] = used[size_t(e2)] = used[size_t(e3)] = true;
                            break;
                        }
                    }
                }
                if (used[size_t(e0)])
                    break;
            }
        }

        // 6b) Promover triángulos (3 ciclos sólidos con área significativa)
        for (int e0 = 0; e0 < edges.size(); ++e0) {
            if (!isSolidPlainEdge(e0))
                continue;
            const int v0 = edges[e0].first;
            const int v1 = edges[e0].second;
            for (int e1 = e0 + 1; e1 < edges.size(); ++e1) {
                if (!isSolidPlainEdge(e1))
                    continue;
                int v2 = -1;
                if (edges[e1].first == v1 && edges[e1].second != v0)
                    v2 = edges[e1].second;
                else if (edges[e1].second == v1 && edges[e1].first != v0)
                    v2 = edges[e1].first;
                if (v2 < 0)
                    continue;
                const int e2 = findUnusedEdge(v2, v0);
                if (e2 < 0 || e2 == e0 || e2 == e1)
                    continue;

                const QPointF p0 = verts[v0], p1 = verts[v1], p2 = verts[v2];
                const double area2 = std::abs((p1.x() - p0.x()) * (p2.y() - p0.y()) -
                                              (p2.x() - p0.x()) * (p1.y() - p0.y()));
                if (area2 >= 500.0) {
                    ShapeItem tri;
                    tri.id = newId();
                    tri.kind = ShapeKind::Triangle;
                    tri.color = pickCycleColor({e0, e1, e2});
                    tri.size = strokeW;
                    tri.closed = true;
                    tri.vertices = {toWorld(p0), toWorld(p1), toWorld(p2)};
                    tri.bounds = computeShapeBounds(tri);
                    result.shapes.push_back(tri);
                    used[size_t(e0)] = used[size_t(e1)] = used[size_t(e2)] = true;
                    break;
                }
            }
        }

        // 6c) Promover cuadriláteros generales (trapecio, paralelogramo, rombo, rectángulo rotado)
        // como Polyline cerrada de 4 vértices (compatible con la familia Quad de la cápsula C3).
        for (int e0 = 0; e0 < edges.size(); ++e0) {
            if (!isSolidPlainEdge(e0))
                continue;
            const int v0 = edges[e0].first;
            const int v1 = edges[e0].second;
            for (int e1 = e0 + 1; e1 < edges.size(); ++e1) {
                if (!isSolidPlainEdge(e1))
                    continue;
                int v2 = -1;
                if (edges[e1].first == v1 && edges[e1].second != v0)
                    v2 = edges[e1].second;
                else if (edges[e1].second == v1 && edges[e1].first != v0)
                    v2 = edges[e1].first;
                if (v2 < 0)
                    continue;
                for (int e2 = 0; e2 < edges.size(); ++e2) {
                    if (e2 == e0 || e2 == e1 || !isSolidPlainEdge(e2))
                        continue;
                    int v3 = -1;
                    if (edges[e2].first == v2 && edges[e2].second != v1 && edges[e2].second != v0)
                        v3 = edges[e2].second;
                    else if (edges[e2].second == v2 && edges[e2].first != v1 && edges[e2].first != v0)
                        v3 = edges[e2].first;
                    if (v3 < 0)
                        continue;
                    const int e3 = findUnusedEdge(v3, v0);
                    if (e3 < 0 || e3 == e0 || e3 == e1 || e3 == e2)
                        continue;

                    const QVector<QPointF> quadPts = {verts[v0], verts[v1], verts[v2], verts[v3]};
                    if (isConvexNonDegenerate(quadPts) && polygonArea(quadPts) >= 450.0) {
                        ShapeItem quad;
                        quad.id = newId();
                        quad.kind = ShapeKind::Polyline;
                        quad.color = pickCycleColor({e0, e1, e2, e3});
                        quad.size = strokeW;
                        quad.closed = true;
                        quad.vertices = {toWorld(quadPts[0]), toWorld(quadPts[1]),
                                         toWorld(quadPts[2]), toWorld(quadPts[3])};
                        quad.bounds = computeShapeBounds(quad);
                        result.shapes.push_back(quad);
                        used[size_t(e0)] = used[size_t(e1)] = used[size_t(e2)] = used[size_t(e3)] = true;
                        break;
                    }
                }
                if (used[size_t(e0)])
                    break;
            }
        }

        // 6d) Promover polígonos convexos de 5 y 6 lados (pentágono, hexágono)
        for (int targetN : {5, 6}) {
            QVector<int> pathVerts;
            QVector<int> pathEdges;
            auto dfsPoly = [&](auto&& self, int curV, int startV, int depth) -> bool {
                if (depth == targetN - 1) {
                    const int lastE = findUnusedEdge(curV, startV);
                    if (lastE < 0 || pathEdges.contains(lastE))
                        return false;
                    QVector<QPointF> pts;
                    pts.reserve(targetN);
                    for (int vi : pathVerts)
                        pts.push_back(verts[vi]);
                    if (!isConvexNonDegenerate(pts) || polygonArea(pts) < 600.0)
                        return false;
                    pathEdges.push_back(lastE);
                    ShapeItem poly;
                    poly.id = newId();
                    poly.kind = ShapeKind::Polyline;
                    poly.color = pickCycleColor(pathEdges);
                    poly.size = strokeW;
                    poly.closed = true;
                    poly.vertices.reserve(targetN);
                    for (const QPointF& p : pts)
                        poly.vertices.push_back(toWorld(p));
                    poly.bounds = computeShapeBounds(poly);
                    result.shapes.push_back(poly);
                    for (int ei : pathEdges)
                        used[size_t(ei)] = true;
                    return true;
                }
                for (int ei = 0; ei < edges.size(); ++ei) {
                    if (!isSolidPlainEdge(ei) || pathEdges.contains(ei))
                        continue;
                    int nextV = -1;
                    if (edges[ei].first == curV)
                        nextV = edges[ei].second;
                    else if (edges[ei].second == curV)
                        nextV = edges[ei].first;
                    if (nextV < 0 || pathVerts.contains(nextV))
                        continue;
                    pathVerts.push_back(nextV);
                    pathEdges.push_back(ei);
                    if (self(self, nextV, startV, depth + 1))
                        return true;
                    pathVerts.pop_back();
                    pathEdges.pop_back();
                }
                return false;
            };
            for (int e0 = 0; e0 < edges.size(); ++e0) {
                if (!isSolidPlainEdge(e0))
                    continue;
                pathVerts = {edges[e0].first, edges[e0].second};
                pathEdges = {e0};
                dfsPoly(dfsPoly, edges[e0].second, edges[e0].first, 1);
            }
        }
    }

    // 7) Añadir círculos, arcos y elipses ANTES de los segmentos sueltos para que attachNewShape
    // enlace automáticamente radios, cuerdas, diámetros y tangentes a las circunferencias.
    for (const CircleRecord& cr : circleRecs) {
        ShapeItem c;
        c.id = newId();
        c.color = cr.color.isValid() ? cr.color : ink;
        c.size = strokeW;
        if (!cr.isArc) {
            c.kind = ShapeKind::Circle;
            c.closed = true;
            c.vertices = {toWorld(cr.center), toWorld(QPointF(cr.center.x() + cr.radius, cr.center.y()))};
        } else {
            c.kind = ShapeKind::Arc;
            c.closed = false;
            // arcGeometry barre en sentido antihorario (pantalla) de vertices[1] a vertices[2]; el orden
            // de la cadena es arbitrario, así que elegir la orientación cuyo barrido sí tiene tinta.
            auto inkAlong = [&](const QPointF& from, const QPointF& to) {
                const double a0 = std::atan2(-(from.y() - cr.center.y()), from.x() - cr.center.x());
                const double a1 = std::atan2(-(to.y() - cr.center.y()), to.x() - cr.center.x());
                const double sweep = std::fmod(a1 - a0 + 4.0 * std::numbers::pi, 2.0 * std::numbers::pi);
                int hits = 0;
                for (int k = 1; k <= 15; ++k) {
                    const double a = a0 + sweep * double(k) / 16.0;
                    const int px = qRound(cr.center.x() + cr.radius * std::cos(a));
                    const int py = qRound(cr.center.y() - cr.radius * std::sin(a));
                    bool hit = false;
                    for (int dy = -2; dy <= 2 && !hit; ++dy)
                        for (int dx = -2; dx <= 2 && !hit; ++dx) {
                            const int xx = px + dx, yy = py + dy;
                            hit = xx >= 0 && xx < W && yy >= 0 && yy < H && rawInkMask[size_t(yy * W + xx)];
                        }
                    hits += hit ? 1 : 0;
                }
                return hits;
            };
            const bool forward = inkAlong(cr.p1, cr.p2) >= inkAlong(cr.p2, cr.p1);
            c.vertices = {toWorld(cr.center), toWorld(forward ? cr.p1 : cr.p2), toWorld(forward ? cr.p2 : cr.p1)};
        }
        c.bounds = computeShapeBounds(c);
        result.shapes.push_back(c);

        // 7b) Si una circunferencia completa tiene un arco parcial resaltado en color saturado
        // (ej. arco azul grueso AB sobre circunferencia negra), superponer un ShapeKind::Arc de ese color.
        if (!cr.isArc && options.preserveColors && !rgbWork.isNull() && cr.radius >= 24.0) {
            constexpr int kArcBins = 72;
            std::array<bool, kArcBins> colored{};
            std::array<int, kArcBins> binH{};
            std::array<int, kArcBins> binS{};
            std::array<int, kArcBins> binV{};
            int coloredCount = 0;
            for (int b = 0; b < kArcBins; ++b) {
                const double ang = (double(b) + 0.5) * (2.0 * std::numbers::pi / double(kArcBins));
                const QPointF pt(cr.center.x() + cr.radius * std::cos(ang),
                                 cr.center.y() + cr.radius * std::sin(ang));
                const int cx = qRound(pt.x());
                const int cy = qRound(pt.y());
                int bestSat = 0;
                QColor bestCol;
                for (int dy = -2; dy <= 2; ++dy) {
                    const int yy = cy + dy;
                    if (yy < 0 || yy >= H)
                        continue;
                    const QRgb* row = reinterpret_cast<const QRgb*>(rgbWork.constScanLine(yy));
                    for (int dx = -2; dx <= 2; ++dx) {
                        const int xx = cx + dx;
                        if (xx < 0 || xx >= W || !rawInkMask[size_t(yy * W + xx)])
                            continue;
                        const QColor qcol(row[xx]);
                        int h = 0, s = 0, v = 0;
                        qcol.getHsv(&h, &s, &v);
                        if (s > bestSat) {
                            bestSat = s;
                            bestCol = qcol;
                        }
                    }
                }
                if (bestSat >= 92) {
                    int h = 0, s = 0, v = 0;
                    bestCol.getHsv(&h, &s, &v);
                    colored[size_t(b)] = true;
                    binH[size_t(b)] = h;
                    binS[size_t(b)] = s;
                    binV[size_t(b)] = v;
                    ++coloredCount;
                }
            }
            // Solo emitir arco resaltado si es un tramo parcial (entre ~25° y ~280°, no el círculo entero)
            if (coloredCount >= 5 && coloredCount <= 56) {
                // Encontrar racha contigua más larga (considerando vuelta 71->0)
                int bestStart = -1, bestLen = 0;
                int start = 0;
                while (start < kArcBins && colored[size_t(start)])
                    ++start;
                if (start < kArcBins) {
                    int curStart = -1, curLen = 0;
                    auto hueGap = [&](int b1, int b2) {
                        const int d = std::abs(binH[size_t(b1)] - binH[size_t(b2)]);
                        return std::min(d, 360 - d);
                    };
                    for (int k = 0; k < kArcBins; ++k) {
                        const int b = (start + k) % kArcBins;
                        const int prevB = (b - 1 + kArcBins) % kArcBins;
                        // Un cambio de tono (ej. tangente verde junto al arco azul) corta la racha
                        if (colored[size_t(b)] && curLen > 0 && hueGap(b, prevB) > 28) {
                            if (curLen > bestLen) {
                                bestLen = curLen;
                                bestStart = curStart;
                            }
                            curStart = -1;
                            curLen = 0;
                        }
                        if (colored[size_t(b)]) {
                            if (curStart < 0)
                                curStart = b;
                            ++curLen;
                        } else {
                            if (curLen > bestLen) {
                                bestLen = curLen;
                                bestStart = curStart;
                            }
                            curStart = -1;
                            curLen = 0;
                        }
                    }
                    if (curLen > bestLen) {
                        bestLen = curLen;
                        bestStart = curStart;
                    }
                }
                if (bestLen >= 5 && bestStart >= 0) {
                    // Calcular color mediano de la racha
                    int midBin = (bestStart + bestLen / 2) % kArcBins;
                    int h = binH[size_t(midBin)];
                    int s = binS[size_t(midBin)];
                    int v = binV[size_t(midBin)];
                    if (options.darkCanvas) {
                        v = std::max(v, 225);
                        s = std::clamp(s, 130, 225);
                    } else {
                        v = std::min(v, 190);
                        s = std::max(s, 140);
                    }
                    double a1 = double(bestStart) * (2.0 * std::numbers::pi / double(kArcBins));
                    double a2 = double((bestStart + bestLen) % kArcBins) * (2.0 * std::numbers::pi / double(kArcBins));
                    // Imantar extremos (cuantizados a 5°) a vértices reales sobre la circunferencia (ej. A, B)
                    auto snapAngle = [&](double& ang) {
                        double bestD = 14.0 * std::numbers::pi / 180.0;
                        double bestAng = ang;
                        for (const Seg2D& sg : rawSegs) {
                            for (const QPointF& ep : {sg.a, sg.b}) {
                                if (std::abs(ptDist(ep, cr.center) - cr.radius) > std::max(4.0, 0.05 * cr.radius))
                                    continue;
                                const double ea = std::atan2(ep.y() - cr.center.y(), ep.x() - cr.center.x());
                                const double d = std::abs(std::remainder(ea - ang, 2.0 * std::numbers::pi));
                                if (d < bestD) {
                                    bestD = d;
                                    bestAng = ea;
                                }
                            }
                        }
                        ang = bestAng;
                    };
                    snapAngle(a1);
                    snapAngle(a2);
                    ShapeItem hiArc;
                    hiArc.id = newId();
                    hiArc.kind = ShapeKind::Arc;
                    hiArc.color = QColor::fromHsv(h, s, v);
                    hiArc.size = std::clamp(strokeW * 1.45, 2.8, 7.5);
                    hiArc.closed = false;
                    // Los bins crecen en sentido horario en pantalla (+y abajo) pero arcGeometry barre en
                    // sentido antihorario de vertices[1] a vertices[2]: el inicio visual es a2.
                    hiArc.vertices = {
                        toWorld(cr.center),
                        toWorld(QPointF(cr.center.x() + cr.radius * std::cos(a2),
                                        cr.center.y() + cr.radius * std::sin(a2))),
                        toWorld(QPointF(cr.center.x() + cr.radius * std::cos(a1),
                                        cr.center.y() + cr.radius * std::sin(a1)))
                    };
                    hiArc.bounds = computeShapeBounds(hiArc);
                    result.shapes.push_back(hiArc);
                }
            }
        }
    }
    for (const EllipseRecord& er : ellipseRecs) {
        ShapeItem el;
        el.id = newId();
        el.kind = ShapeKind::Ellipse;
        el.color = er.color.isValid() ? er.color : ink;
        el.size = strokeW;
        el.closed = true;
        el.vertices = {toWorld(QPointF(er.center.x() - er.rx, er.center.y() - er.ry)),
                       toWorld(QPointF(er.center.x() + er.rx, er.center.y() + er.ry))};
        el.bounds = computeShapeBounds(el);
        result.shapes.push_back(el);
    }

    // 8) Añadir segmentos restantes (alturas, diagonales, radios, cuerdas, flechas, líneas punteadas) y enlazarlos
    for (int i = 0; i < rawSegs.size(); ++i) {
        if (used[size_t(i)])
            continue;
        ShapeItem line;
        line.id = newId();
        line.kind = ShapeKind::Line;
        line.color = rawSegs[i].color.isValid() ? rawSegs[i].color : ink;
        line.size = strokeW;
        line.linePattern = rawSegs[i].pattern;
        line.lineEnding = rawSegs[i].ending;
        line.vertices = {toWorld(rawSegs[i].a), toWorld(rawSegs[i].b)};
        line.bounds = computeShapeBounds(line);
        result.shapes.push_back(line);
        attachNewShape(result.shapes);
    }

    // 9) Añadir marcas nativas de ángulo recto (90°) y arcos de ángulo (α, θ)
    for (const auto& m : rightAngleMarks) {
        const QPointF w0 = toWorld(m[0]);
        const QPointF w1 = toWorld(m[1]);
        const QPointF w2 = toWorld(m[2]);
        bool coveredByRightTriangle = false;
        for (const ShapeItem& existing : result.shapes) {
            if (existing.kind != ShapeKind::Triangle || existing.vertices.size() < 3)
                continue;
            for (int i = 0; i < 3; ++i) {
                const QPointF c = existing.vertices[i];
                if (ptDist(c, w1) > 6.0)
                    continue;
                const QPointF u = existing.vertices[(i + 1) % 3] - c;
                const QPointF v = existing.vertices[(i + 2) % 3] - c;
                const double lu = std::hypot(u.x(), u.y());
                const double lv = std::hypot(v.x(), v.y());
                if (lu > 18.0 && lv > 18.0 &&
                    std::abs((u.x() * v.x() + u.y() * v.y()) / (lu * lv)) <= 0.016) {
                    coveredByRightTriangle = true;
                    break;
                }
            }
            if (coveredByRightTriangle)
                break;
        }
        if (coveredByRightTriangle)
            continue;

        ShapeItem ra;
        ra.id = newId();
        ra.kind = ShapeKind::RightAngle;
        ra.color = ink;
        ra.size = strokeW;
        ra.vertices = {w0, w1, w2};
        ra.bounds = computeShapeBounds(ra);
        result.shapes.push_back(ra);
        attachNewShape(result.shapes);
    }

    for (int ai = 0; ai < angleArcMarks.size(); ++ai) {
        const auto& m = angleArcMarks[ai];
        ShapeItem am;
        am.id = newId();
        am.kind = ShapeKind::AngleMarker;
        am.label = autoVertexAngleLabel(); // solo el arco (sin repetir los lados ni la medida en grados)
        am.color = ai < angleArcColors.size() ? angleArcColors[ai] : ink;
        am.size = std::clamp(strokeW * 0.85, 1.4, 3.2);
        am.closed = false;
        am.vertices = {toWorld(m[0]), toWorld(m[1]), toWorld(m[2])};
        am.bounds = computeShapeBounds(am);
        result.shapes.push_back(am);
        attachNewShape(result.shapes);
    }

    // 10) Reconstruir regiones sombreadas nativas (ShapeKind::ShadedRegion) desde shadedCoreMask,
    // verificando que la mancha sombreada realmente cubra >= 52% de la cara cerrada topológica
    // (evita que un ángulo coloreado pequeño inunde todo un círculo o triángulo).
    if (options.detectShadedRegions && !shadedSeeds.isEmpty() && !result.shapes.isEmpty()) {
        QColor shadeCol = options.darkCanvas ? QColor(QStringLiteral("#38bdf8"))
                                             : QColor(QStringLiteral("#64748b"));
        const double invMapX = (targetRect.width() > 1e-6) ? (double(W) / targetRect.width()) : 1.0;
        const double invMapY = (targetRect.height() > 1e-6) ? (double(H) / targetRect.height()) : 1.0;
        QVector<ShapeItem> addedShades;
        for (const QPointF& sd : shadedSeeds) {
            const QPointF wPt = toWorld(sd);
            bool alreadyCovered = false;
            for (const ShapeItem& existing : addedShades) {
                if (existing.bounds.contains(wPt) && containsShapeInterior(existing, wPt)) {
                    alreadyCovered = true;
                    break;
                }
            }
            if (alreadyCovered)
                continue;
            if (auto region = shadedRegionAt(wPt, result.shapes, shadeCol, ShadePattern::Diagonal)) {
                // Verificar cobertura real de shadedCoreMask dentro de la cara devuelta
                const QRectF rb = region->bounds;
                int insideFace = 0;
                int insideMask = 0;
                constexpr int kGrid = 12;
                for (int gy = 0; gy < kGrid; ++gy) {
                    const double wy = rb.top() + (double(gy) + 0.5) * rb.height() / double(kGrid);
                    const int py = qRound((wy - targetRect.top()) * invMapY);
                    for (int gx = 0; gx < kGrid; ++gx) {
                        const double wx = rb.left() + (double(gx) + 0.5) * rb.width() / double(kGrid);
                        if (!containsShapeInterior(*region, QPointF(wx, wy)))
                            continue;
                        ++insideFace;
                        const int px = qRound((wx - targetRect.left()) * invMapX);
                        if (px >= 0 && px < W && py >= 0 && py < H &&
                            (shadedCoreMask[size_t(py * W + px)] || shadedZone[size_t(py * W + px)])) {
                            ++insideMask;
                        }
                    }
                }
                if (insideFace >= 6 && double(insideMask) / double(insideFace) >= 0.52) {
                    region->id = newId();
                    addedShades.push_back(*region);
                }
            }
        }
        for (const ShapeItem& sh : addedShades)
            result.shapes.push_back(sh);
    }

    // 11) Enriquecer labelRegions con recorte limpio sin líneas, color semántico y rol de vértice
    QVector<QPointF> geomAnchors;
    for (const Seg2D& s : rawSegs) {
        geomAnchors.push_back(s.a);
        geomAnchors.push_back(s.b);
    }
    for (const CircleRecord& cr : circleRecs)
        geomAnchors.push_back(cr.center);

    result.labelRegions.reserve(workLabels.size());
    for (const WorkLabelBox& lb : workLabels) {
        VectorizeLabelRegion lr;
        lr.rectPx = QRectF(lb.rect.left() * origScaleX, lb.rect.top() * origScaleY,
                           lb.rect.width() * origScaleX, lb.rect.height() * origScaleY);
        lr.cleanCrop = lb.cleanCrop;
        lr.semanticColor = lb.semanticColor;

        const double aspect = lb.rect.width() / std::max(1.0, lb.rect.height());
        const bool compact = (aspect >= 0.38 && aspect <= 1.55 && lb.rect.height() <= diagRoiLen * 0.16);
        if (compact) {
            const QPointF c = lb.rect.center();
            // Comprobar si está junto a un vértice/extremo/tangencia/centro (y NO dentro de un ángulo)
            bool nearAnchor = false;
            const double anchorDist = std::clamp(0.12 * diagRoiLen, 22.0, 56.0);
            for (const QPointF& a : geomAnchors) {
                if (ptDist(c, a) <= anchorDist) {
                    nearAnchor = true;
                    break;
                }
            }
            if (!nearAnchor) {
                for (const CircleRecord& cr : circleRecs) {
                    const double d = ptDist(c, cr.center);
                    if (std::abs(d - cr.radius) <= 28.0) {
                        nearAnchor = true;
                        break;
                    }
                }
            }
            // Si está dentro de un círculo cerca de un vértice con ángulo agudo (interior), no forzar mayúscula
            bool insideCircleNearRim = false;
            for (const CircleRecord& cr : circleRecs) {
                const double d = ptDist(c, cr.center);
                if (d < cr.radius - 6.0 && d > cr.radius * 0.28) {
                    insideCircleNearRim = true;
                    break;
                }
            }
            lr.isVertexCandidate = nearAnchor && !insideCircleNearRim;
            // ¿Está dentro de la abertura de un ángulo marcado (incógnita x, α, θ)?
            for (const auto& m : angleArcMarks) {
                const QPointF v = m[0];
                const QPointF d1 = m[1] - v, d2 = m[2] - v, dc = c - v;
                const double arcR = 0.32 * std::min(std::hypot(d1.x(), d1.y()), std::hypot(d2.x(), d2.y()));
                const double dist = std::hypot(dc.x(), dc.y());
                if (arcR < 4.0 || dist > arcR * 1.9)
                    continue;
                const double c1 = d1.x() * dc.y() - d1.y() * dc.x();
                const double c2 = dc.x() * d2.y() - dc.y() * d2.x();
                const double c12 = d1.x() * d2.y() - d1.y() * d2.x();
                if ((c12 >= 0.0 && c1 >= 0.0 && c2 >= 0.0) || (c12 < 0.0 && c1 <= 0.0 && c2 <= 0.0)) {
                    lr.insideAngleMarker = true;
                    lr.isVertexCandidate = false;
                    break;
                }
            }
        }
        result.labelRegions.push_back(std::move(lr));
    }

    result.elapsedMs = timer.elapsed();
    return result;
}

} // namespace

VectorizeResult vectorizeGeometryFromImage(const QImage& image,
                                           const QRectF& targetRect,
                                           const VectorizeOptions& options) {
    return vectorizeGeometryInternal(image, targetRect, options, /*allowIslandSplit=*/true);
}

} // namespace finily
