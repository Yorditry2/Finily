#include "ui/editor/EditorPaperSheet.h"

#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/PageTemplates.h"
#include "engine/UserTemplates.h"
#include "ui/CanvasWidget.h"
#include "ui/FileDialogs.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorColorPopover.h"
#include "ui/home/SheetWidgets.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSignalBlocker>

#include <algorithm>
#include <array>
#include <cmath>

namespace finily {

namespace {

enum GalleryCard {
    CardWhite = 0,
    CardCream = 1,
    CardGray = 2,
    CardCustom = 3,
    CardGreen = 4,
    CardNavy = 5,
    CardBlack = 6,
    CardTemplates = 7,
    kGalleryCount = 8
};

struct PresetColor {
    int card;
    const char* hex;
    const char* name;
};

constexpr std::array<PresetColor, 6> kPresetColors = {{
    {CardWhite, "#FFFFFF", "Blanco"},
    {CardCream, "#F8F4E8", "Crema"},
    {CardGray, "#EFF1F5", "Gris"},
    {CardGreen, "#16302A", "Verde pizarra"},
    {CardNavy, "#1B2A4A", "Azul noche"},
    {CardBlack, "#1A1B22", "Negro"},
}};

constexpr std::array<BackgroundTemplate, 4> kCorePatterns = {
    BackgroundTemplate::Grid,
    BackgroundTemplate::Dots,
    BackgroundTemplate::Ruled,
    BackgroundTemplate::Blank,
};

constexpr std::array<double, 4> kMmScales = {0.8, 1.0, 1.4, 2.0};

struct ExtraTemplateSpec {
    BackgroundTemplate tpl;
    const char* name;
};

constexpr std::array<ExtraTemplateSpec, 11> kExtraTemplates = {{
    {BackgroundTemplate::Engineering, "Milimetrado"},
    {BackgroundTemplate::Isometric, "Isométrica"},
    {BackgroundTemplate::Cornell, "Cornell"},
    {BackgroundTemplate::School, "Escolar"},
    {BackgroundTemplate::Schedule, "Horario"},
    {BackgroundTemplate::WeekPlan, "Semana"},
    {BackgroundTemplate::CornellNotes, "Cornell hoja"},
    {BackgroundTemplate::ClassBoard, "Pizarra"},
    {BackgroundTemplate::TodoList, "Pendientes"},
    {BackgroundTemplate::Flashcards, "Fichas"},
    {BackgroundTemplate::TwoColumn, "Dos columnas"},
}};

bool isLandscapeFormat(PageFormat f) {
    return f == PageFormat::A4Landscape || f == PageFormat::A5Landscape
        || f == PageFormat::LetterLandscape || f == PageFormat::LegalLandscape
        || f == PageFormat::Slide16x9 || f == PageFormat::Tablet;
}

bool supportsOrientation(PageFormat f) {
    return f != PageFormat::Infinite && f != PageFormat::Square && f != PageFormat::Slide16x9;
}

PageFormat withOrientation(PageFormat f, bool landscape) {
    switch (f) {
    case PageFormat::A4:
    case PageFormat::A4Landscape: return landscape ? PageFormat::A4Landscape : PageFormat::A4;
    case PageFormat::A5:
    case PageFormat::A5Landscape: return landscape ? PageFormat::A5Landscape : PageFormat::A5;
    case PageFormat::Letter:
    case PageFormat::LetterLandscape: return landscape ? PageFormat::LetterLandscape : PageFormat::Letter;
    case PageFormat::Legal:
    case PageFormat::LegalLandscape: return landscape ? PageFormat::LegalLandscape : PageFormat::Legal;
    case PageFormat::Tablet:
    case PageFormat::TabletPortrait: return landscape ? PageFormat::Tablet : PageFormat::TabletPortrait;
    default: return f;
    }
}

QString formatName(PageFormat f) {
    switch (f) {
    case PageFormat::Infinite: return QStringLiteral("Pizarra infinita");
    case PageFormat::A4:
    case PageFormat::A4Landscape: return QStringLiteral("A4");
    case PageFormat::A5:
    case PageFormat::A5Landscape: return QStringLiteral("A5");
    case PageFormat::Letter:
    case PageFormat::LetterLandscape: return QStringLiteral("Carta");
    case PageFormat::Legal:
    case PageFormat::LegalLandscape: return QStringLiteral("Legal");
    case PageFormat::Square: return QStringLiteral("1:1");
    case PageFormat::Slide16x9: return QStringLiteral("16:9");
    case PageFormat::Tablet:
    case PageFormat::TabletPortrait: return QStringLiteral("Tableta");
    }
    return QStringLiteral("A4");
}

QString templateName(BackgroundTemplate tpl) {
    if (isUserTemplate(tpl)) {
        const QString name = userTemplateName(tpl);
        return name.isEmpty() ? QStringLiteral("Propia") : name;
    }
    switch (tpl) {
    case BackgroundTemplate::Blank: return QStringLiteral("Lisa");
    case BackgroundTemplate::Grid: return QStringLiteral("Cuadrícula");
    case BackgroundTemplate::Dots: return QStringLiteral("Puntos");
    case BackgroundTemplate::Ruled: return QStringLiteral("Rayas");
    default: break;
    }
    for (const ExtraTemplateSpec& t : kExtraTemplates)
        if (t.tpl == tpl)
            return QString::fromUtf8(t.name);
    return QStringLiteral("Lisa");
}

bool isCorePattern(BackgroundTemplate tpl) {
    return std::find(kCorePatterns.begin(), kCorePatterns.end(), tpl) != kCorePatterns.end();
}

bool hasSpacingControl(BackgroundTemplate tpl) {
    return tpl != BackgroundTemplate::Blank && !isPageTemplate(tpl) && !isUserTemplate(tpl);
}

int nearestMmIndex(double scale) {
    int best = 0;
    double bestDist = 1e9;
    for (int i = 0; i < int(kMmScales.size()); ++i) {
        const double d = std::abs(scale - kMmScales[size_t(i)]);
        if (d < bestDist) {
            bestDist = d;
            best = i;
        }
    }
    return best;
}

bool isSameBaseFormat(PageFormat a, PageFormat b) {
    if (a == PageFormat::Infinite || b == PageFormat::Infinite)
        return a == b;
    return withOrientation(a, false) == withOrientation(b, false);
}

QVector<PageFormat> formatChoices() {
    QVector<PageFormat> list;
    if (tabletUi())
        list.append(PageFormat::Tablet);
    list << PageFormat::A4 << PageFormat::Letter << PageFormat::A5 << PageFormat::Legal
         << PageFormat::Square << PageFormat::Slide16x9 << PageFormat::Infinite;
    return list;
}

QColor presetHexForCard(int card) {
    for (const PresetColor& pc : kPresetColors)
        if (pc.card == card)
            return QColor(QLatin1String(pc.hex));
    return {};
}

QString presetNameForCard(int card) {
    for (const PresetColor& pc : kPresetColors)
        if (pc.card == card)
            return QString::fromUtf8(pc.name);
    return {};
}

// Muestra limpia estilo Finily solo cuando la hoja actual está completamente vacía.
void paintSampleArtwork(QPainter& p, const QRectF& box, bool darkPaper) {
    p.save();
    p.translate(box.left(), box.top());
    p.scale(box.width() / 220.0, box.height() / 138.0);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);

    const QColor ink = darkPaper ? QColor(QStringLiteral("#F1F5F9")) : QColor(QStringLiteral("#1E293B"));
    const QColor redStroke = darkPaper ? QColor(QStringLiteral("#F87171")) : QColor(QStringLiteral("#DC2626"));
    const QColor redFill = darkPaper ? QColor(248, 113, 113, 38) : QColor(220, 38, 38, 32);
    const QColor blueStroke = darkPaper ? QColor(QStringLiteral("#60A5FA")) : QColor(QStringLiteral("#2563EB"));
    const QColor blueFill = darkPaper ? QColor(96, 165, 250, 38) : QColor(37, 99, 235, 32);
    const QColor greenStroke = darkPaper ? QColor(QStringLiteral("#4ADE80")) : QColor(QStringLiteral("#16A34A"));
    const QColor greenFill = darkPaper ? QColor(74, 222, 128, 36) : QColor(22, 163, 74, 34);
    const QColor hl = darkPaper ? QColor(250, 204, 21, 95) : QColor(250, 204, 21, 130);

    // Triángulo rectángulo 3-4-5 con cuadrados en los lados
    p.setPen(QPen(redStroke, 1.1));
    p.setBrush(redFill);
    p.drawRect(QRectF(20.0, 52.0, 28.0, 28.0));

    p.setPen(QPen(blueStroke, 1.1));
    p.setBrush(blueFill);
    p.drawRect(QRectF(48.0, 80.0, 36.0, 36.0));

    p.setPen(QPen(greenStroke, 1.1));
    p.setBrush(greenFill);
    p.drawPolygon(QPolygonF{{48.0, 52.0}, {84.0, 80.0}, {112.0, 44.0}, {76.0, 16.0}});

    p.setPen(QPen(ink, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPolygon(QPolygonF{{48.0, 52.0}, {48.0, 80.0}, {84.0, 80.0}});
    p.drawPolyline(QPolygonF{{48.0, 74.0}, {54.0, 74.0}, {54.0, 80.0}});

    p.setFont(editorFont(8.5, QFont::Medium));
    p.setPen(redStroke);
    p.drawText(QRectF(20.0, 52.0, 28.0, 28.0), Qt::AlignCenter, QStringLiteral("a²"));
    p.setPen(blueStroke);
    p.drawText(QRectF(48.0, 80.0, 36.0, 36.0), Qt::AlignCenter, QStringLiteral("b²"));
    p.setPen(greenStroke);
    p.drawText(QRectF(66.0, 35.0, 28.0, 24.0), Qt::AlignCenter, QStringLiteral("c²"));

    // Ecuación destacada a la derecha
    p.setPen(QPen(blueStroke, 0.9));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(126.0, 40.0, 36.0, 14.0), 4.0, 4.0);
    p.setFont(editorFont(7.0, QFont::DemiBold));
    p.drawText(QRectF(126.0, 40.0, 36.0, 14.0), Qt::AlignCenter, QStringLiteral("Ejemplo"));

    p.setPen(Qt::NoPen);
    p.setBrush(hl);
    p.drawRoundedRect(QRectF(126.0, 61.0, 68.0, 11.0), 3.0, 3.0);

    p.setFont(editorFont(9.0, QFont::DemiBold));
    p.setPen(ink);
    p.drawText(QRectF(126.0, 58.0, 78.0, 16.0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("a² + b² = c²"));
    p.setFont(editorFont(7.8, QFont::Medium));
    p.drawText(QRectF(126.0, 74.0, 78.0, 13.0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("3² + 4² = c²"));
    p.drawText(QRectF(126.0, 86.0, 78.0, 13.0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("9 + 16 = 25"));
    p.setPen(greenStroke);
    p.setFont(editorFont(8.5, QFont::DemiBold));
    p.drawText(QRectF(126.0, 99.0, 78.0, 14.0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("c = 5"));
    p.restore();
}

// Renderiza la tinta real en fondo transparente UNA sola vez adaptándola para hojas claras u oscuras.
QImage renderAdaptedForeground(const PageData& page, const QRectF& worldBounds, bool darkSheet, qreal dpr) {
    if (worldBounds.isEmpty() || worldBounds.width() <= 1.0 || worldBounds.height() <= 1.0)
        return {};
    const qreal maxLogical = 360.0;
    const qreal ar = worldBounds.width() / worldBounds.height();
    const QSizeF logical = ar >= 1.0 ? QSizeF(maxLogical, std::max(28.0, maxLogical / ar))
                                     : QSizeF(std::max(28.0, maxLogical * ar), maxLogical);
    const QSize px(std::max(16, qRound(logical.width() * dpr)),
                   std::max(16, qRound(logical.height() * dpr)));
    QImage out(px, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.scale(double(px.width()) / worldBounds.width(), double(px.height()) / worldBounds.height());
    p.translate(-worldBounds.left(), -worldBounds.top());

    for (bool pdf : {true, false}) {
        for (const ImageItem& item : page.images) {
            if (item.isPdfPage != pdf || item.image.isNull())
                continue;
            drawImageItem(p, item, item.image);
        }
    }
    for (const ShapeItem& shape : page.shapes) {
        if (shape.kind != ShapeKind::ShadedRegion)
            continue;
        ShapeItem copy = shape;
        copy.color = resolveAdaptableInkColor(shape.color, darkSheet);
        drawShape(p, copy);
    }
    for (const Stroke& stroke : page.strokes) {
        if (stroke.tool != ToolType::Highlighter)
            continue;
        drawStroke(p, stroke, !darkSheet);
    }
    for (const ShapeItem& shape : page.shapes) {
        if (shape.kind == ShapeKind::ShadedRegion)
            continue;
        ShapeItem copy = shape;
        copy.color = resolveAdaptableInkColor(shape.color, darkSheet);
        drawShape(p, copy);
    }
    for (const Stroke& stroke : page.strokes) {
        if (stroke.tool == ToolType::Highlighter)
            continue;
        Stroke copy = stroke;
        copy.color = resolveAdaptableInkColor(stroke.color, darkSheet);
        copy.cachedShapeHash = 0; // fuerza reuso seguro sin contaminar la caché de color del lienzo
        drawStroke(p, copy, !darkSheet);
    }
    for (const TextItem& item : page.texts) {
        TextItem copy = item;
        copy.color = resolveAdaptableInkColor(item.color, darkSheet);
        drawTextItem(p, copy);
    }
    p.end();
    out.setDevicePixelRatio(dpr);
    return out;
}

} // namespace

// Galería 4×2 (o 2×4 en pantalla estrecha) estilo Finily/iPadOS con vista previa en vivo.
class PaperGalleryView : public QWidget {
public:
    explicit PaperGalleryView(QWidget* parent) : QWidget(parent) {
        setMouseTracking(true);
        m_pal = editorPaletteFor(false);
    }

    std::function<void(int cardIndex)> onCardPicked;

    void capture(const PageData* page, PageFormat docFormat) {
        release();
        if (!page)
            return;
        m_hasPdf = std::any_of(page->images.cbegin(), page->images.cend(),
                               [](const ImageItem& item) { return item.isPdfPage && !item.rect.isEmpty(); });
        m_hasContent = !page->strokes.isEmpty() || !page->shapes.isEmpty()
                    || !page->images.isEmpty() || !page->texts.isEmpty();
        if (!m_hasContent)
            return;
        QRectF bounds = !page->notesSheetRect.isEmpty() ? page->notesSheetRect : sheetRectForPageFormat(docFormat);
        if (m_hasPdf) {
            for (const ImageItem& item : page->images) {
                if (item.isPdfPage && !item.rect.isEmpty()) {
                    bounds = item.rect;
                    break;
                }
            }
        }
        if (bounds.isEmpty()) {
            bounds = contentBounds(*page);
            if (bounds.isEmpty())
                return;
            bounds.adjust(-28.0, -28.0, 28.0, 28.0);
        }
        const qreal dpr = std::clamp(devicePixelRatioF(), 1.0, 2.0);
        m_fgLight = renderAdaptedForeground(*page, bounds, false, dpr);
        m_fgDark = renderAdaptedForeground(*page, bounds, true, dpr);
    }

    void setState(ThemeId themeId, const QColor& color, const QColor& customColor, bool usingCustomColor,
                  BackgroundTemplate tpl, double scale, PageFormat format, bool darkUi) {
        m_themeId = themeId;
        m_color = color.isValid() ? color : QColor(Qt::white);
        m_customColor = customColor.isValid() ? customColor : QColor(QStringLiteral("#FEF3C7"));
        m_usingCustomColor = usingCustomColor;
        m_tpl = tpl;
        m_scale = clampTemplateScale(scale);
        m_format = format;
        m_dark = darkUi;
        m_pal = editorPaletteFor(darkUi);
        update();
    }

    void release() {
        m_fgLight = {};
        m_fgDark = {};
        m_hasContent = false;
        m_hasPdf = false;
        m_hover = -1;
    }

protected:
    int cols() const { return width() >= 680 ? 4 : 2; }

    QRectF cardRect(int index) const {
        const int c = cols();
        const int rows = (kGalleryCount + c - 1) / c;
        const qreal gapX = 16.0;
        const qreal gapY = 34.0;
        const qreal padX = 10.0;
        const qreal padTop = 8.0;
        const qreal padBottom = 30.0;
        const qreal availW = std::max(80.0, width() - 2.0 * padX - (c - 1) * gapX);
        const qreal availH = std::max(80.0, height() - padTop - padBottom - (rows - 1) * gapY);
        const qreal maxCardW = availW / c;
        const qreal maxCardH = availH / rows;
        const qreal targetAr = 1.48;
        qreal cw = std::min(maxCardW, 240.0);
        qreal ch = cw / targetAr;
        if (ch > maxCardH) {
            ch = maxCardH;
            cw = ch * targetAr;
        }
        const qreal gridW = c * cw + (c - 1) * gapX;
        const qreal gridH = rows * ch + (rows - 1) * gapY;
        const qreal startX = (width() - gridW) * 0.5;
        const qreal startY = padTop + (height() - padTop - padBottom - gridH) * 0.5;
        const int col = index % c;
        const int row = index / c;
        return {startX + col * (cw + gapX), startY + row * (ch + gapY), cw, ch};
    }

    int cardAt(const QPointF& pos) const {
        for (int i = 0; i < kGalleryCount; ++i) {
            if (cardRect(i).adjusted(-4.0, -4.0, 4.0, 28.0).contains(pos))
                return i;
        }
        return -1;
    }

    void paintCardContent(QPainter& p, const QRectF& sheetBox, const QColor& paper, BackgroundTemplate tpl) const {
        QPainterPath clip;
        clip.addRoundedRect(sheetBox, 10.0, 10.0);
        p.save();
        p.setClipPath(clip);
        p.fillRect(sheetBox, paper);

        const ThemeConfig pageTheme = effectiveThemeConfig(m_themeId, paper);
        if (isUserTemplate(tpl)) {
            const QImage img = userTemplateImage(tpl);
            if (!img.isNull())
                p.drawImage(sheetBox, img);
        } else if (tpl != BackgroundTemplate::Blank) {
            const QRectF rawSheet = sheetRectForPageFormat(m_format);
            const QRectF sheetWorld = rawSheet.isEmpty() ? QRectF(0.0, 0.0, 880.0, 560.0) : rawSheet;
            const double previewZoom = std::max(sheetBox.width() / std::max(1.0, sheetWorld.width()),
                                                sheetBox.height() / std::max(1.0, sheetWorld.height())); // sin franja vacía abajo
            p.save();
            p.translate(sheetBox.topLeft());
            p.scale(previewZoom, previewZoom);
            p.translate(-sheetWorld.topLeft());
            drawBackgroundTemplate(p, tpl, pageTheme, Viewport{0.0, 0.0, 1.0}, sheetWorld, m_scale, sheetWorld);
            p.restore();
        }

        if (m_hasContent) {
            const QImage& fg = pageTheme.isDark ? m_fgDark : m_fgLight;
            if (!fg.isNull()) {
                const QSizeF fgLogical = QSizeF(fg.size()) / std::max(1.0, fg.devicePixelRatio());
                const QSizeF fit = fgLogical.scaled(sheetBox.adjusted(6.0, 6.0, -6.0, -6.0).size(), Qt::KeepAspectRatio);
                QRectF target(QPointF(), fit);
                target.moveCenter(sheetBox.center());
                p.drawImage(target, fg);
            }
        } else if (!isUserTemplate(tpl) && !isPageTemplate(tpl)) {
            paintSampleArtwork(p, sheetBox, pageTheme.isDark);
        }
        p.restore();

        p.setPen(QPen(m_dark ? QColor(255, 255, 255, 42) : QColor(0, 0, 0, 32), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(clip);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);

        const bool extraActive = !isCorePattern(m_tpl);
        const bool portrait = supportsOrientation(m_format) && !isLandscapeFormat(m_format);
        const QRectF rawSheet = sheetRectForPageFormat(m_format);
        const QSizeF sheetRatio = rawSheet.isEmpty() ? QSizeF(1.48, 1.0) : rawSheet.size();

        for (int i = 0; i < kGalleryCount; ++i) {
            const QRectF slot = cardRect(i);
            const bool isCustomCard = (i == CardCustom);
            const bool isTplCard = (i == CardTemplates);
            const bool selected = isCustomCard ? m_usingCustomColor
                                : isTplCard ? extraActive
                                : (!m_usingCustomColor && presetHexForCard(i).rgb() == m_color.rgb());

            QString caption;
            if (isCustomCard) {
                caption = QStringLiteral("Otro color");
            } else if (isTplCard) {
                caption = extraActive ? templateName(m_tpl) : QStringLiteral("Plantillas");
            } else {
                caption = presetNameForCard(i);
            }

            if (isCustomCard && !m_usingCustomColor) {
                // Tarjeta «+» limpia estilo Apple para añadir cualquier color libre.
                p.setPen(Qt::NoPen);
                p.setBrush(m_hover == i ? m_pal.fill2 : m_pal.subtle);
                p.drawRoundedRect(slot, 12.0, 12.0);
                p.setPen(QPen(m_pal.sep, 1.25, Qt::DashLine));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(slot.adjusted(1.0, 1.0, -1.0, -1.0), 11.0, 11.0);
                paintUiIcon(&p, QRectF(slot.center() - QPointF(14.0, 14.0), QSizeF(28.0, 28.0)),
                            QStringLiteral("plus"), m_pal.text2);
            } else {
                const QColor paper = isCustomCard ? m_customColor : isTplCard ? m_color : presetHexForCard(i);
                const BackgroundTemplate cardTpl = isTplCard
                    ? (extraActive ? m_tpl : BackgroundTemplate::Engineering)
                    : (isCorePattern(m_tpl) ? m_tpl : BackgroundTemplate::Grid);

                QRectF sheetBox = slot;
                if (portrait) {
                    p.setPen(Qt::NoPen);
                    p.setBrush(m_pal.subtle);
                    p.drawRoundedRect(slot, 12.0, 12.0);
                    const QSizeF fit = sheetRatio.scaled(slot.adjusted(12.0, 8.0, -12.0, -8.0).size(), Qt::KeepAspectRatio);
                    sheetBox = QRectF(QPointF(), fit);
                    sheetBox.moveCenter(slot.center());
                }
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(0, 0, 0, m_dark ? 66 : 20));
                p.drawRoundedRect(sheetBox.translated(0.0, 2.5), 10.0, 10.0);

                paintCardContent(p, sheetBox, paper, cardTpl);

                if (isCustomCard) {
                    const QRectF badge(sheetBox.right() - 28.0, sheetBox.bottom() - 28.0, 22.0, 22.0);
                    p.setPen(Qt::NoPen);
                    p.setBrush(QColor(0, 0, 0, 130));
                    p.drawEllipse(badge);
                    paintUiIcon(&p, badge.adjusted(4.5, 4.5, -4.5, -4.5), QStringLiteral("palette"), Qt::white);
                } else if (isTplCard) {
                    const QRectF badge(sheetBox.right() - 28.0, sheetBox.bottom() - 28.0, 22.0, 22.0);
                    p.setPen(Qt::NoPen);
                    p.setBrush(QColor(0, 0, 0, 130));
                    p.drawEllipse(badge);
                    paintUiIcon(&p, badge.adjusted(4.5, 4.5, -4.5, -4.5), QStringLiteral("grid"), Qt::white);
                }
            }

            if (selected || m_hover == i) {
                const qreal penW = selected ? 2.6 : 1.4;
                p.setPen(QPen(selected ? m_pal.selectionBlue : m_pal.text2, penW));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(slot.adjusted(-2.5, -2.5, 2.5, 2.5), 14.0, 14.0);
            }

            p.setFont(editorFont(13.5, selected ? QFont::DemiBold : QFont::Medium));
            p.setPen(selected ? m_pal.text : m_pal.text2);
            const QRectF labelBox(slot.left() - 4.0, slot.bottom() + 7.0, slot.width() + 8.0, 20.0);
            p.drawText(labelBox, Qt::AlignCenter,
                       p.fontMetrics().elidedText(caption, Qt::ElideRight, int(labelBox.width())));
        }
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        const int h = cardAt(e->position());
        if (h == m_hover)
            return;
        m_hover = h;
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }

    void leaveEvent(QEvent*) override {
        if (m_hover != -1) {
            m_hover = -1;
            update();
        }
    }

    void mousePressEvent(QMouseEvent* e) override {
        m_pressCard = e->button() == Qt::LeftButton ? cardAt(e->position()) : -1;
        e->accept();
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        const int pressed = std::exchange(m_pressCard, -1);
        const int at = cardAt(e->position());
        e->accept();
        if (pressed >= 0 && pressed == at && onCardPicked)
            onCardPicked(at);
    }

private:
    QImage m_fgLight;
    QImage m_fgDark;
    ThemeId m_themeId = ThemeId::PaperLight;
    QColor m_color{Qt::white};
    QColor m_customColor{QStringLiteral("#FEF3C7")};
    BackgroundTemplate m_tpl = BackgroundTemplate::Grid;
    double m_scale = 1.0;
    PageFormat m_format = PageFormat::A4;
    EditorPalette m_pal;
    bool m_dark = false;
    bool m_usingCustomColor = false;
    bool m_hasContent = false;
    bool m_hasPdf = false;
    int m_hover = -1;
    int m_pressCard = -1;
};

EditorPaperSheet::EditorPaperSheet(CanvasWidget* canvas, QWidget* parent)
    : EditorSheet(QSize(980, 640), QStringLiteral("Papel"), QStringLiteral("Aplicar"), true, parent),
      m_canvas(canvas) {
    m_gallery = new PaperGalleryView(m_card);
    m_gallery->onCardPicked = [this](int cardIndex) { onGalleryCardPicked(cardIndex); };

    m_tplSeg = new EditorSegControl(m_card);
    m_tplSeg->setStrong(true);
    m_tplSeg->setFixedHeight(38);
    m_tplSeg->setOptions({QStringLiteral("Cuadrícula"), QStringLiteral("Puntos"),
                          QStringLiteral("Rayas"), QStringLiteral("Lisa")});
    connect(m_tplSeg, &EditorSegControl::currentIndexChanged, this, [this](int i) {
        if (i >= 0 && i < int(kCorePatterns.size())) {
            m_tpl = kCorePatterns[size_t(i)];
            syncDockControls();
            syncGallery();
        }
    });

    m_mmSeg = new EditorSegControl(m_card);
    m_mmSeg->setStrong(true);
    m_mmSeg->setFixedHeight(38);
    m_mmSeg->setOptions({QStringLiteral("4 mm"), QStringLiteral("5 mm"),
                         QStringLiteral("7 mm"), QStringLiteral("10 mm")});
    connect(m_mmSeg, &EditorSegControl::currentIndexChanged, this, [this](int i) {
        if (i >= 0 && i < int(kMmScales.size())) {
            m_scale = kMmScales[size_t(i)];
            syncGallery();
        }
    });

    m_scopeSeg = new EditorSegControl(m_card);
    m_scopeSeg->setStrong(true);
    m_scopeSeg->setFixedHeight(36);
    m_scopeSeg->setOptions({QStringLiteral("Solo esta hoja"), QStringLiteral("Todo el cuaderno")});
    connect(m_scopeSeg, &EditorSegControl::currentIndexChanged, this, [this](int i) {
        m_currentPageOnly = (i == 0);
    });

    m_orientSeg = new EditorSegControl(m_card);
    m_orientSeg->setStrong(true);
    m_orientSeg->setFixedHeight(36);
    m_orientSeg->setOptions({QStringLiteral("Vertical"), QStringLiteral("Horizontal")});
    connect(m_orientSeg, &EditorSegControl::currentIndexChanged, this, [this](int i) {
        m_format = withOrientation(m_format, i == 1);
        syncGallery();
    });

    m_formatBtn = new EditorPillButton(QStringLiteral("Tamaño: A4"), false, m_card);
    connect(m_formatBtn, &EditorPillButton::clicked, this, [this] {
        setSubView(QStringLiteral("format"));
    });

    m_form = new EditorForm(m_card);
    m_form->hide();
    connect(m_form, &EditorForm::tapped, this, &EditorPaperSheet::onSubTapped);
    connect(m_form, &EditorForm::segmentPicked, this, &EditorPaperSheet::onSubPicked);

    m_backBtn = new EditorPillButton(QStringLiteral("Atrás"), false, m_card);
    m_backBtn->hide();
    connect(m_backBtn, &EditorPillButton::clicked, this, &EditorPaperSheet::goBack);

    m_colors = new EditorColorPopover(m_card);
    m_colors->setDropperVisible(false);
    connect(m_colors, &EditorColorPopover::colorPicked, this, [this](const QColor& c) {
        if (!c.isValid())
            return;
        m_color = c;
        m_customColor = c;
        m_usingCustomColor = true;
        syncGallery();
    });
    connect(m_colors, &EditorColorPopover::finished, m_colors, &QWidget::hide);
    for (QWidget* w : {static_cast<QWidget*>(m_gallery), static_cast<QWidget*>(m_form), static_cast<QWidget*>(m_card)})
        w->installEventFilter(this);

    connect(this, &EditorSheet::accepted, this, [this] {
        if (m_canvas)
            m_canvas->applyPaperStyle(m_color, m_tpl, m_scale, m_format, m_currentPageOnly);
        emit applied();
        closeSheet();
    });
}

void EditorPaperSheet::openPaper() {
    if (!m_canvas)
        return;
    m_subView.clear();
    if (m_colors)
        m_colors->hide();
    m_themeId = m_canvas->themeId();
    m_color = m_canvas->paperColor();
    m_usingCustomColor = std::none_of(kPresetColors.begin(), kPresetColors.end(), [this](const PresetColor& pc) {
        return QColor(QLatin1String(pc.hex)).rgb() == m_color.rgb();
    });
    if (m_usingCustomColor)
        m_customColor = m_color;
    m_tpl = m_canvas->backgroundTemplate();
    m_scale = clampTemplateScale(m_canvas->templateScale());
    m_format = m_canvas->pageFormat();
    m_currentPageOnly = m_canvas->currentPageHasCustomStyle();

    m_gallery->capture(m_canvas->pageDataAt(m_canvas->currentPageIndex()), m_format);
    setSheetTitle(QStringLiteral("Papel"));
    m_backBtn->hide();
    if (m_cancelBtn)
        m_cancelBtn->show();
    m_form->hide();
    m_gallery->show();
    syncDockControls();
    syncGallery();
    openSheet();
}

bool EditorPaperSheet::goBack() {
    if (m_colors && m_colors->isVisible()) {
        m_colors->hide();
        return true;
    }
    if (m_subView.isEmpty())
        return false;
    setSubView(QString());
    return true;
}

void EditorPaperSheet::setSubView(const QString& subView) {
    m_subView = subView;
    const bool sub = !m_subView.isEmpty();
    m_backBtn->setVisible(sub);
    if (m_cancelBtn)
        m_cancelBtn->setVisible(!sub);
    m_gallery->setVisible(!sub);
    m_form->setVisible(sub);
    for (QWidget* w : {static_cast<QWidget*>(m_tplSeg), static_cast<QWidget*>(m_mmSeg),
                       static_cast<QWidget*>(m_scopeSeg), static_cast<QWidget*>(m_orientSeg),
                       static_cast<QWidget*>(m_formatBtn)})
        w->setVisible(!sub);
    setSheetTitle(m_subView == QLatin1String("templates") ? QStringLiteral("Plantillas")
                  : m_subView == QLatin1String("format") ? QStringLiteral("Tamaño de hoja")
                                                         : QStringLiteral("Papel"));
    if (sub)
        rebuildSubForm(false);
    else
        syncDockControls();
    layoutBody(QRect(tabletUi() ? (m_card->width() - std::min(1000, m_card->width())) / 2 : 0,
                     kHeader,
                     tabletUi() ? std::min(1000, m_card->width()) : m_card->width(),
                     m_card->height() - kHeader));
    syncGallery();
}

void EditorPaperSheet::applyEditorTheme(bool dark) {
    EditorSheet::applyEditorTheme(dark);
    m_tplSeg->applyEditorTheme(dark);
    m_mmSeg->applyEditorTheme(dark);
    m_scopeSeg->applyEditorTheme(dark);
    m_orientSeg->applyEditorTheme(dark);
    m_formatBtn->applyEditorTheme(dark);
    m_form->applyEditorTheme(dark);
    m_backBtn->applyEditorTheme(dark);
    m_colors->applyEditorTheme(dark);
    syncGallery();
}

void EditorPaperSheet::layoutBody(const QRect& body) {
    if (m_backBtn->isVisible())
        m_backBtn->move(m_cancelBtn ? m_cancelBtn->x() : 12, 12);

    const bool sub = !m_subView.isEmpty();
    if (sub) {
        const int fw = std::min(640, std::max(280, body.width() - 44));
        m_form->setGeometry(body.left() + (body.width() - fw) / 2, body.top() + 8, fw, std::max(80, body.height() - 18));
        return;
    }

    const int dockH = 104;
    const int galleryH = std::max(180, body.height() - dockH - 12);
    const int gw = std::min(960, std::max(280, body.width() - 32));
    m_gallery->setGeometry(body.left() + (body.width() - gw) / 2, body.top() + 6, gw, galleryH);

    // Fila 1: exactamente como la maqueta (Cuadrícula/Puntos/Rayas/Lisa | 4/5/7/10 mm).
    const int row1Y = m_gallery->geometry().bottom() + 12;
    const int tplW = std::min(340, std::max(240, body.width() - 280));
    const int mmW = 248;
    const int gap = 14;
    if (tplW + gap + mmW <= body.width() - 24) {
        const int startX = body.left() + (body.width() - (tplW + gap + mmW)) / 2;
        m_tplSeg->setGeometry(startX, row1Y, tplW, 38);
        m_mmSeg->setGeometry(startX + tplW + gap, row1Y, mmW, 38);
    } else {
        const int w = std::max(220, body.width() - 32);
        m_tplSeg->setGeometry(body.left() + (body.width() - w) / 2, row1Y - 2, w, 36);
        m_mmSeg->setGeometry(body.left() + (body.width() - std::min(w, 260)) / 2, row1Y + 38, std::min(w, 260), 34);
    }

    // Fila 2: Solo esta hoja / Todo el cuaderno · Vertical / Horizontal · Tamaño.
    const int row2Y = m_mmSeg->geometry().bottom() + 12;
    const int scopeW = 274;
    const bool showOrient = supportsOrientation(m_format);
    const int orientW = showOrient ? 196 : 0;
    const int fmtW = std::max(122, m_formatBtn->sizeHint().width());
    const int total2 = scopeW + (showOrient ? 12 + orientW : 0) + 12 + fmtW;
    int x2 = body.left() + std::max(12, (body.width() - total2) / 2);
    m_scopeSeg->setGeometry(x2, row2Y, scopeW, 36);
    x2 += scopeW + 12;
    m_orientSeg->setVisible(showOrient && !sub);
    if (showOrient) {
        m_orientSeg->setGeometry(x2, row2Y, orientW, 36);
        x2 += orientW + 12;
    }
    m_formatBtn->setGeometry(x2, row2Y, fmtW, 36);
}

void EditorPaperSheet::hideEvent(QHideEvent* event) {
    EditorSheet::hideEvent(event);
    if (m_colors)
        m_colors->hide();
    m_gallery->release();
}

bool EditorPaperSheet::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::MouseButtonPress && m_colors && m_colors->isVisible() && watched != m_colors) {
        const auto* me = static_cast<QMouseEvent*>(event);
        const QPoint localInColors = m_colors->mapFromGlobal(me->globalPosition().toPoint());
        if (!m_colors->rect().contains(localInColors)) {
            m_colors->hide();
            event->accept();
            return true;
        }
    }
    return EditorSheet::eventFilter(watched, event);
}

void EditorPaperSheet::syncGallery() {
    m_gallery->setState(m_themeId, m_color, m_customColor, m_usingCustomColor,
                        m_tpl, m_scale, m_format, m_dark);
}

void EditorPaperSheet::syncDockControls() {
    {
        const QSignalBlocker b(m_tplSeg);
        int idx = -1;
        for (int i = 0; i < int(kCorePatterns.size()); ++i)
            if (kCorePatterns[size_t(i)] == m_tpl)
                idx = i;
        m_tplSeg->setCurrentIndex(idx);
    }
    const bool spacingOn = hasSpacingControl(m_tpl);
    {
        const QSignalBlocker b(m_mmSeg);
        m_mmSeg->setCurrentIndex(nearestMmIndex(m_scale));
        m_mmSeg->setEnabled(spacingOn);
        m_mmSeg->setGraphicsEffect(nullptr);
    }
    {
        const QSignalBlocker b(m_scopeSeg);
        m_scopeSeg->setCurrentIndex(m_currentPageOnly ? 0 : 1);
    }
    {
        const QSignalBlocker b(m_orientSeg);
        m_orientSeg->setCurrentIndex(isLandscapeFormat(m_format) ? 1 : 0);
        m_orientSeg->setVisible(m_subView.isEmpty() && supportsOrientation(m_format));
    }
    m_formatBtn->setText(QStringLiteral("Tamaño: %1").arg(formatName(m_format)));
}

void EditorPaperSheet::onGalleryCardPicked(int cardIndex) {
    if (cardIndex == CardCustom) {
        openCustomColor();
        return;
    }
    if (cardIndex == CardTemplates) {
        setSubView(QStringLiteral("templates"));
        return;
    }
    const QColor c = presetHexForCard(cardIndex);
    if (!c.isValid())
        return;
    m_color = c;
    m_usingCustomColor = false;
    syncGallery();
}

void EditorPaperSheet::openCustomColor() {
    m_colors->applyEditorTheme(m_dark);
    m_colors->setPaletteMode(false);
    m_colors->setColor(m_usingCustomColor ? m_customColor : m_color);
    m_colors->move((m_card->width() - m_colors->width()) / 2, (m_card->height() - m_colors->height()) / 2);
    m_colors->show();
    m_colors->raise();
}

void EditorPaperSheet::importUserTemplate() {
    const QString path = files::open(window(), QStringLiteral("Cargar plantilla propia"), QString(),
                                     QStringLiteral("Imágenes o PDF (*.png *.jpg *.jpeg *.webp *.pdf)"));
    if (path.isEmpty())
        return;
    if (const auto added = addUserTemplate(path)) {
        m_tpl = *added;
        setSubView(QString());
    }
}

void EditorPaperSheet::onSubTapped(const QString& id) {
    if (id == QLatin1String("importTpl")) {
        importUserTemplate();
    } else if (id.startsWith(QLatin1String("fmt_"))) {
        const PageFormat chosen = static_cast<PageFormat>(id.mid(4).toInt());
        if (supportsOrientation(chosen) && supportsOrientation(m_format))
            m_format = withOrientation(chosen, isLandscapeFormat(m_format));
        else
            m_format = chosen;
        setSubView(QString());
    }
}

void EditorPaperSheet::onSubPicked(const QString& id, int index) {
    if (id != QLatin1String("extraTpls"))
        return;
    if (index < int(kExtraTemplates.size())) {
        m_tpl = kExtraTemplates[size_t(index)].tpl;
    } else {
        const auto mine = userTemplates();
        const int ui = index - int(kExtraTemplates.size());
        if (ui >= 0 && ui < mine.size())
            m_tpl = mine.at(ui).tpl;
    }
    setSubView(QString());
}

void EditorPaperSheet::rebuildSubForm(bool keepScroll) {
    QVector<EditorFormRow> rows;
    using Row = EditorFormRow;

    if (m_subView == QLatin1String("templates")) {
        rows.append({Row::Action, QStringLiteral("importTpl"), QStringLiteral("Cargar plantilla propia (imagen o PDF)")});
        rows.append(Row{Row::Gap});
        rows.append({Row::Title, {}, QStringLiteral("Plantillas especiales y mías")});

        const QVector<UserTemplate> mine = userTemplates();
        QVector<BackgroundTemplate> tpls;
        QStringList labels;
        int activeIdx = -1;
        for (const ExtraTemplateSpec& t : kExtraTemplates) {
            if (t.tpl == m_tpl)
                activeIdx = int(tpls.size());
            tpls.append(t.tpl);
            labels.append(QString::fromUtf8(t.name));
        }
        for (const UserTemplate& u : mine) {
            if (u.tpl == m_tpl)
                activeIdx = int(tpls.size());
            tpls.append(u.tpl);
            labels.append(u.name.size() > 14 ? u.name.left(13) + QStringLiteral("…") : u.name);
        }
        Row tiles;
        tiles.kind = Row::Tiles;
        tiles.id = QStringLiteral("extraTpls");
        tiles.options = labels;
        tiles.index = activeIdx;
        const QColor paper = m_color;
        tiles.tile = [tpls, paper](QPainter& p, const QRectF& r, int i, const EditorPalette& pal) {
            const BackgroundTemplate tpl = tpls.at(i);
            const QSizeF ratio(4.0, 3.0);
            QRectF box(QPointF(), ratio.scaled(r.size(), Qt::KeepAspectRatio));
            box.moveCenter(r.center());
            QPainterPath shape;
            shape.addRoundedRect(box, 6.0, 6.0);
            p.save();
            p.setClipPath(shape);
            if (isUserTemplate(tpl)) {
                const QImage img = userTemplateImage(tpl);
                if (!img.isNull())
                    p.drawImage(box, img);
                else
                    p.fillRect(box, paper);
            } else {
                p.fillRect(box, paper);
                paintPattern(p, box, tpl, 9.0, isDarkPaper(paper));
            }
            p.restore();
            p.setPen(QPen(pal.sep, 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawPath(shape);
        };
        rows.append(tiles);
    } else if (m_subView == QLatin1String("format")) {
        rows.append({Row::Title, {}, QStringLiteral("Elige el tamaño de hoja")});
        for (PageFormat f : formatChoices()) {
            rows.append({Row::Check, QStringLiteral("fmt_%1").arg(int(f)), formatName(f), QString(),
                         isSameBaseFormat(f, m_format)});
        }
    }
    m_form->setRows(rows, keepScroll);
}

} // namespace finily
