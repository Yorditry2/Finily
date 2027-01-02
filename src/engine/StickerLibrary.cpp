#include "engine/StickerLibrary.h"

#include "core/ShapeProtocols.h"
#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"

#include <QFontMetricsF>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cmath>
#include <utility>

namespace finily {
namespace {

QColor resolveSemanticColor(const QColor& c, const ThemeConfig& theme) {
    const QString hex = c.name(QColor::HexRgb).toLower();
    QColor mapped = c;
    if (hex == QLatin1String("#f8fafc")) {
        mapped = theme.isDark ? QColor(QStringLiteral("#f1f5f9")) : QColor(QStringLiteral("#18181b"));
    } else if (hex == QLatin1String("#38bdf8")) {
        mapped = theme.isDark ? QColor(QStringLiteral("#38bdf8")) : QColor(QStringLiteral("#0284c7"));
    } else if (hex == QLatin1String("#facc15")) {
        mapped = theme.isDark ? QColor(QStringLiteral("#facc15")) : QColor(QStringLiteral("#d97706"));
    } else if (hex == QLatin1String("#4ade80")) {
        mapped = theme.isDark ? QColor(QStringLiteral("#4ade80")) : QColor(QStringLiteral("#16a34a"));
    }
    mapped.setAlpha(c.alpha());
    return mapped;
}

TextItem makeBannerText(const QString& text,
                        const QColor& color,
                        double fontSize,
                        double centerX,
                        double yEdge,
                        bool placeAbove) {
    const double safeFontSize = std::max(8.0, fontSize);
    const QFontMetricsF metrics(textFont(safeFontSize));
    TextItem item;
    item.text = text;
    item.color = color;
    item.fontSize = safeFontSize;
    const double posY = placeAbove ? (yEdge - metrics.height()) : yEdge;
    item.pos = QPointF(centerX - metrics.horizontalAdvance(text) * 0.5, posY);
    item.bounds = textBounds(item);
    return item;
}

Stroke deserializeStroke(const QJsonObject& o) {
    Stroke s;
    const int rawTool = o[QStringLiteral("tool")].toInt(0);
    s.tool = static_cast<ToolType>(
        std::clamp(rawTool, int(ToolType::Pen), int(ToolType::Highlighter)));
    s.color = QColor(o[QStringLiteral("color")].toString(QStringLiteral("#f8fafc")));
    if (!s.color.isValid())
        s.color = QColor(QStringLiteral("#f8fafc"));
    const double rawSize = o[QStringLiteral("size")].toDouble(2.6);
    s.size = std::isfinite(rawSize) ? std::clamp(rawSize, 0.2, 200.0) : 2.6;
    const double rawOpacity = o[QStringLiteral("opacity")].toDouble(1.0);
    s.opacity = std::isfinite(rawOpacity) ? std::clamp(rawOpacity, 0.0, 1.0) : 1.0;
    const int rawPattern = o[QStringLiteral("linePattern")].toInt(0);
    s.linePattern = static_cast<LinePattern>(
        std::clamp(rawPattern, int(LinePattern::Solid), int(LinePattern::Dimension)));
    const int rawProfile = o[QStringLiteral("pressureProfile")].toInt(0);
    s.pressureProfile = static_cast<PressureProfile>(
        std::clamp(rawProfile, int(PressureProfile::Light), int(PressureProfile::Firm)));
    if (rawProfile == int(PressureProfile::Custom)) {
        if (const auto curve = pressureCurveFromJson(o[QStringLiteral("pressureCurve")])) {
            s.pressureProfile = PressureProfile::Custom;
            s.pressureCurve = *curve;
        }
    }
    const double rawSensitivity = o[QStringLiteral("pressureSensitivity")].toDouble(0.5);
    s.pressureSensitivity =
        std::isfinite(rawSensitivity) ? std::clamp(rawSensitivity, 0.0, 1.0) : 0.5;
    s.hasHardwarePressure = o[QStringLiteral("hasHardwarePressure")].toBool(false);
    s.fluid = o[QStringLiteral("fluid")].toBool(false);
    if (s.tool == ToolType::Ballpoint) {
        s.tool = ToolType::Pen;
        s.tipStyle = int(PenTip::Ballpoint);
    } else {
        const int maxTip = (s.tool == ToolType::Highlighter) ? 2 : int(PenTip::Count) - 1;
        s.tipStyle = std::clamp(o[QStringLiteral("tipStyle")].toInt(0), 0, maxTip);
    }
    const QJsonArray pts = o[QStringLiteral("points")].toArray();
    s.points.reserve(pts.size());
    for (const auto& v : pts) {
        const QJsonArray pa = v.toArray();
        if (pa.size() < 2)
            continue;
        const double px = pa[0].toDouble();
        const double py = pa[1].toDouble();
        if (!std::isfinite(px) || !std::isfinite(py))
            continue;
        StrokePoint sp;
        sp.x = px;
        sp.y = py;
        if (pa.size() >= 3) {
            const double pr = pa[2].toDouble(0.5);
            sp.pressure = std::isfinite(pr) ? std::clamp(pr, 0.0, 1.0) : 0.5;
        }
        if (pa.size() >= 4) {
            const double ts = pa[3].toDouble(0.0);
            if (std::isfinite(ts) && std::abs(ts) <= 9e15)
                sp.timestampMs = static_cast<qint64>(ts);
        }
        if (pa.size() >= 5) {
            const double tx = pa[4].toDouble(0.0);
            sp.tiltX = std::isfinite(tx) ? std::clamp(tx, -60.0, 60.0) : 0.0;
        }
        if (pa.size() >= 6) {
            const double ty = pa[5].toDouble(0.0);
            sp.tiltY = std::isfinite(ty) ? std::clamp(ty, -60.0, 60.0) : 0.0;
        }
        s.points.append(sp);
    }
    s.bounds = computeBounds(s.points, s.size);
    return s;
}

ShapeItem deserializeShape(const QJsonObject& o) {
    ShapeItem sh;
    const int rawKind = o[QStringLiteral("kind")].toInt(0);
    sh.kind = static_cast<ShapeKind>(
        std::clamp(rawKind, int(ShapeKind::Line), int(ShapeKind::AngleMarker)));
    sh.color = QColor(o[QStringLiteral("color")].toString(QStringLiteral("#f8fafc")));
    if (!sh.color.isValid())
        sh.color = QColor(QStringLiteral("#f8fafc"));
    const double rawSize = o[QStringLiteral("size")].toDouble(2.6);
    sh.size = std::isfinite(rawSize) ? std::clamp(rawSize, 0.2, 200.0) : 2.6;
    const double rawOpacity = o[QStringLiteral("opacity")].toDouble(1.0);
    sh.opacity = std::isfinite(rawOpacity) ? std::clamp(rawOpacity, 0.0, 1.0) : 1.0;
    const int rawPattern = o[QStringLiteral("linePattern")].toInt(0);
    sh.linePattern = static_cast<LinePattern>(
        std::clamp(rawPattern, int(LinePattern::Solid), int(LinePattern::Dimension)));
    const int rawEnding = o[QStringLiteral("lineEnding")].toInt(0);
    sh.lineEnding = static_cast<LineEnding>(
        std::clamp(rawEnding, int(LineEnding::None), int(LineEnding::DoubleArrow)));
    sh.label = o[QStringLiteral("label")].toString();
    sh.closed = o[QStringLiteral("closed")].toBool(false);
    const int rawShade = o[QStringLiteral("shadePattern")].toInt(0);
    sh.shadePattern = static_cast<ShadePattern>(
        std::clamp(rawShade, int(ShadePattern::Soft), int(ShadePattern::Grid)));
    sh.shadeLayer = std::clamp(o[QStringLiteral("shadeLayer")].toInt(0), 0, 2);
    sh.solidKind = std::clamp(o[QStringLiteral("solidKind")].toInt(0), 0, kLastSolidKind);
    const QJsonArray verts = o[QStringLiteral("vertices")].toArray();
    sh.vertices.reserve(verts.size());
    for (const auto& v : verts) {
        const QJsonArray pa = v.toArray();
        if (pa.size() < 2)
            continue;
        const double vx = pa[0].toDouble();
        const double vy = pa[1].toDouble();
        if (std::isfinite(vx) && std::isfinite(vy))
            sh.vertices.append(QPointF(vx, vy));
    }
    const QJsonArray cs = o[QStringLiteral("shadeContourStarts")].toArray();
    for (const auto& v : cs) {
        const int idx = v.toInt(-1);
        if (idx > 0 && idx < sh.vertices.size())
            sh.shadeContourStarts.append(idx);
    }
    const QJsonObject boundary = o[QStringLiteral("shadeBoundary")].toObject();
    for (auto it = boundary.constBegin(); it != boundary.constEnd(); ++it) {
        const int side = it.value().toInt(0);
        if (!it.key().isEmpty() && side >= 1 && side <= 3)
            sh.shadeBoundary.insert(it.key(), side);
    }
    const QJsonArray probe = o[QStringLiteral("shadeProbe")].toArray();
    if (probe.size() == 2 && probe[0].isDouble() && probe[1].isDouble()) {
        const double px = probe[0].toDouble();
        const double py = probe[1].toDouble();
        if (std::isfinite(px) && std::isfinite(py))
            sh.shadeProbe = QPointF(px, py);
    }
    sh.shadeVisible = o[QStringLiteral("shadeVisible")].toBool(true);
    sh.bounds = computeShapeBounds(sh);
    return sh;
}

TextItem deserializeText(const QJsonObject& o) {
    TextItem t;
    const double rawX = o[QStringLiteral("x")].toDouble(0.0);
    const double rawY = o[QStringLiteral("y")].toDouble(0.0);
    t.pos = QPointF(std::isfinite(rawX) ? rawX : 0.0, std::isfinite(rawY) ? rawY : 0.0);
    t.text = o[QStringLiteral("text")].toString();
    t.color = QColor(o[QStringLiteral("color")].toString(QStringLiteral("#f8fafc")));
    if (!t.color.isValid())
        t.color = QColor(QStringLiteral("#f8fafc"));
    const double rawFont = o[QStringLiteral("fontSize")].toDouble(16.0);
    t.fontSize = std::isfinite(rawFont) ? std::clamp(rawFont, 1.0, 1000.0) : 16.0;
    t.bounds = textBounds(t);
    return t;
}

QRectF unionContentBounds(const QVector<ShapeItem>& shapes,
                          const QVector<Stroke>& strokes,
                          const QVector<TextItem>& texts) {
    QRectF total;
    bool hasAny = false;
    auto unite = [&](const QRectF& r) {
        if (r.isNull() || !std::isfinite(r.x()) || !std::isfinite(r.y()))
            return;
        total = hasAny ? total.united(r) : r;
        hasAny = true;
    };
    for (const auto& sh : shapes)
        unite(sh.bounds.isValid() ? sh.bounds : computeShapeBounds(sh));
    for (const auto& st : strokes)
        unite(st.bounds.isValid() ? st.bounds : computeBounds(st.points, st.size));
    for (const auto& tx : texts)
        unite(tx.bounds.isValid() ? tx.bounds : textBounds(tx));
    return hasAny ? total : QRectF(-100.0, -60.0, 200.0, 120.0);
}

} // namespace

QVector<StickerTemplate> stickersFromJson(const QByteArray& json) {
    QVector<StickerTemplate> out;
    for (const auto& val : QJsonDocument::fromJson(json).object()[QStringLiteral("stickers")].toArray()) {
        const QJsonObject obj = val.toObject();
        StickerTemplate tpl;
        tpl.title = obj[QStringLiteral("title")].toString().trimmed();
        tpl.category = obj[QStringLiteral("category")].toString().trimmed();
        tpl.formula = obj[QStringLiteral("formula")].toString();
        for (const auto& sv : obj[QStringLiteral("strokes")].toArray())
            tpl.strokes.append(deserializeStroke(sv.toObject()));
        for (const auto& shv : obj[QStringLiteral("shapes")].toArray())
            tpl.shapes.append(deserializeShape(shv.toObject()));
        for (const auto& tv : obj[QStringLiteral("texts")].toArray())
            tpl.texts.append(deserializeText(tv.toObject()));
        if (!tpl.strokes.isEmpty() || !tpl.shapes.isEmpty() || !tpl.texts.isEmpty())
            out.append(std::move(tpl));
    }
    return out;
}

InstantiatedSticker instantiateSticker(const StickerTemplate& tpl,
                                       const QPointF& centerWorld,
                                       const ThemeConfig& theme,
                                       double scale) {
    InstantiatedSticker out;
    out.groupId = freshId();
    out.title = tpl.title;

    const double sc = std::clamp(scale, 0.2, 5.0);

    // 1. Copiar, escalar y adaptar colores del diagrama base
    out.shapes.reserve(tpl.shapes.size() + 3);
    for (ShapeItem sh : tpl.shapes) {
        sh.color = resolveSemanticColor(sh.color, theme);
        sh.size = std::max(0.8, sh.size * sc);
        for (QPointF& v : sh.vertices)
            v *= sc;
        if (!sh.shadeBoundary.isEmpty() || !sh.shadeProbe.isNull())
            sh.shadeProbe *= sc;
        sh.bounds = computeShapeBounds(sh);
        out.shapes.append(sh);
    }

    out.strokes.reserve(tpl.strokes.size());
    for (Stroke st : tpl.strokes) {
        st.color = resolveSemanticColor(st.color, theme);
        st.size = std::max(0.8, st.size * sc);
        for (StrokePoint& pt : st.points) {
            pt.x *= sc;
            pt.y *= sc;
        }
        st.cachedPath = QPainterPath();
        st.cachedShapeHash = 0;
        st.bounds = computeBounds(st.points, st.size);
        out.strokes.append(st);
    }

    out.texts.reserve(tpl.texts.size() + 2);
    for (TextItem tx : tpl.texts) {
        tx.color = resolveSemanticColor(tx.color, theme);
        const QFontMetricsF oldM(textFont(tx.fontSize));
        const QPointF oldCenter(tx.pos.x() + oldM.horizontalAdvance(tx.text) * 0.5,
                                tx.pos.y() + oldM.height() * 0.5);
        tx.fontSize = std::max(8.0, tx.fontSize * sc);
        const QFontMetricsF newM(textFont(tx.fontSize));
        const QPointF newCenter = oldCenter * sc;
        tx.pos = QPointF(newCenter.x() - newM.horizontalAdvance(tx.text) * 0.5,
                         newCenter.y() - newM.height() * 0.5);
        tx.bounds = textBounds(tx);
        out.texts.append(tx);
    }

    // Orden de capas limpio para plantillas integradas:
    // 0: rellenos -> 1: arcos y ángulos rectos -> 2: figuras -> 3: marcas de congruencia
    auto layerOf = [](const ShapeItem& s) -> int {
        if (s.kind == ShapeKind::ShadedRegion)
            return 0;
        if (s.kind == ShapeKind::AngleMarker || s.kind == ShapeKind::RightAngle)
            return 1;
        if (isEdgeMark(s))
            return 3;
        return 2;
    };
    std::stable_sort(out.shapes.begin(), out.shapes.end(),
                     [&](const ShapeItem& a, const ShapeItem& b) {
                         return layerOf(a) < layerOf(b);
                     });

    const QRectF diagramBounds = unionContentBounds(out.shapes, out.strokes, out.texts);
    const QColor mainInk = resolveSemanticColor(QColor(QStringLiteral("#f8fafc")), theme);
    const QColor accent1 = resolveSemanticColor(QColor(QStringLiteral("#38bdf8")), theme);

    // 2. El nombre arriba y la fórmula debajo
    if (!tpl.title.isEmpty())
        out.texts.append(makeBannerText(tpl.title, accent1, 13.5 * sc, diagramBounds.center().x(),
                                        diagramBounds.top() - 9.0 * sc, true));
    if (!tpl.formula.isEmpty())
        out.texts.append(makeBannerText(tpl.formula, mainInk, 13.5 * sc, diagramBounds.center().x(),
                                        diagramBounds.bottom() + 9.0 * sc, false));

    // 3. Centrar exactamente en centerWorld y asignar UUIDs + groupId compartido
    const QRectF totalBounds = unionContentBounds(out.shapes, out.strokes, out.texts);
    const QPointF delta = centerWorld - totalBounds.center();

    for (ShapeItem& sh : out.shapes) {
        translateShape(sh, delta);
        if (!sh.shadeBoundary.isEmpty() || !sh.shadeProbe.isNull())
            sh.shadeProbe += delta;
        sh.bounds = computeShapeBounds(sh);
        sh.id = freshId();
        sh.groupId = out.groupId;
        sh.locked = false;
    }

    for (Stroke& st : out.strokes) {
        for (StrokePoint& pt : st.points) {
            pt.x += delta.x();
            pt.y += delta.y();
        }
        st.cachedPath = QPainterPath();
        st.cachedShapeHash = 0;
        st.bounds = computeBounds(st.points, st.size);
        st.id = freshId();
        st.groupId = out.groupId;
    }

    for (TextItem& tx : out.texts) {
        tx.pos += delta;
        tx.bounds = textBounds(tx);
        tx.id = freshId();
        tx.groupId = out.groupId;
        tx.locked = false;
    }

    return out;
}

} // namespace finily
