#pragma once

#include <QColor>
#include <QHash>
#include <QImage>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>

namespace finily {

struct StrokePoint {
    double x = 0.0;
    double y = 0.0;
    double pressure = 0.5;   // Hardware Wacom pressure [0.0, 1.0]
    qint64 timestampMs = 0;  // Monotonic timestamp in ms
    double tiltX = 0.0;      // Wacom X tilt in degrees [-60, 60]
    double tiltY = 0.0;      // Wacom Y tilt in degrees [-60, 60]
};

enum class PressureProfile {
    Light,   // Mano ligera: firme y fluida sin presionar fuerte
    Normal,  // Balanceada
    Firm,    // Expresiva / mayor rango dinámico
    Custom   // Curva propia de la calibración guiada (ver PressureCurve)
};

// Curva de presión por usuario (3 floats): presión cruda efectiva [minP, maxP] -> [0,1] con t^gamma.
// Se guarda en cada trazo Custom para que no cambie si el usuario recalibra después.
struct PressureCurve {
    float minP = 0.0f;
    float maxP = 1.0f;
    float gamma = 1.0f;
    bool operator==(const PressureCurve& o) const {
        return minP == o.minP && maxP == o.maxP && gamma == o.gamma;
    }
    bool isValid() const {
        return std::isfinite(minP) && std::isfinite(maxP) && std::isfinite(gamma)
               && minP >= 0.0f && maxP <= 1.0f && maxP - minP >= 0.05f
               && gamma >= 0.3f && gamma <= 3.0f;
    }
    PressureCurve sanitized() const {
        PressureCurve c;
        if (!std::isfinite(minP) || !std::isfinite(maxP) || !std::isfinite(gamma))
            return c;
        c.minP = std::clamp(minP, 0.0f, 0.90f);
        c.maxP = std::clamp(maxP, c.minP + 0.05f, 1.0f);
        c.gamma = std::clamp(gamma, 0.3f, 3.0f);
        return c;
    }
};

// Normaliza la presión cruda con la curva del usuario (resultado en [0,1]).
inline double applyPressureCurve(double raw, const PressureCurve& curve) {
    const PressureCurve c = curve.sanitized();
    const double t = std::clamp((raw - double(c.minP)) / double(c.maxP - c.minP), 0.0, 1.0);
    return std::pow(t, double(c.gamma));
}

enum class ToolType {
    Pen,
    Ballpoint,
    Highlighter,
    Shape,
    Polyline,
    Lasso,
    Text,
    Laser,
    Eraser,
    Hand,
    Fill,
    Select,
    Show // en clase: tocar algo por mostrar lo muestra, y nada se elige ni se mueve
};

enum class PenTip : int {
    Ballpoint = 0,
    Fountain = 1,
    Pencil = 2,
    Chalk = 3,
    Calligraphy = 4,
    Count = 5
};

inline constexpr std::array<double, 3> kPressurePresetValues = {0.45, 0.78, 1.0};
inline constexpr std::array<double, 3> kStabilizerPresetValues = {0.15, 0.42, 0.78};

inline int pressurePresetIndex(double sensitivity) {
    if (sensitivity <= 0.60)
        return 0;
    if (sensitivity <= 0.90)
        return 1;
    return 2;
}

inline int stabilizerPresetIndex(double stabilizer) {
    if (stabilizer <= 0.28)
        return 0;
    if (stabilizer <= 0.60)
        return 1;
    return 2;
}

enum class ShapeKind {
    Line,
    Circle,
    Ellipse,
    Triangle,
    Rectangle,
    Radical,
    Polyline,
    Curve,
    RightAngle,
    Brace,
    Axes,
    ShadedRegion,
    Solid3D,
    Arc,
    Sector,
    AngleMarker
};

constexpr int kLastSolidKind = 11;

enum class ShadePattern {
    Soft,
    Diagonal,
    Dotted,
    Solid,
    Crosshatch,
    Grid
};

enum class EraserMode {
    Stroke,
    Partial,
    Area
};

struct EraserTargets {
    bool ink = true;         // Pen, Ballpoint y texto
    bool highlighter = true; // Resaltador
    bool shapes = false;     // Figuras y regiones sombreadas
    bool images = false;
    bool operator==(const EraserTargets&) const = default;
};

struct LassoTargetFilter {
    bool ink = true;         // Letras: trazos de pluma y texto escrito
    bool highlighter = true; // Resaltado
    bool shapes = true;      // Figuras y regiones
    bool images = true;      // Imágenes
    bool operator==(const LassoTargetFilter&) const = default;
};

enum class LaserMode {
    Dot = 0,
    Trail = 1
};

enum class HandwritingMode : int {
    Font = 0,          // Convierte a fuente manuscrita (estilo StarNote)
    PolishStrokes = 1  // Conserva y pule los trazos propios (geométrico, 0 MB IA)
};

struct HandwritingStylePreset {
    int fontIndex = 10;
    const char* label = "";
};

inline constexpr std::array<HandwritingStylePreset, 5> kHandwritingStyles = {{
    {10, "Redonda"},
    {8, "Cuaderno"},
    {1, "Cursiva"},
    {11, "Caligráfica"},
    {0, "Limpia"},
}};

struct HandwritingBeautifyConfig {
    bool autoEnabled = false;
    HandwritingMode mode = HandwritingMode::Font;
    int fontIndex = 10;              // 10 = Patrick Hand (Redonda)
    bool followWriting = true;       // Tamaño y espaciado siguen la escritura
    double uniformFontSize = 24.0;   // [12.0 .. 72.0] cuando followWriting == false
    double uniformLineHeight = 1.22; // [0.95 .. 2.00] cuando followWriting == false
    bool snapToPaperLines = true;    // Alinear a líneas del papel (rayado/cuadrícula)
    bool operator==(const HandwritingBeautifyConfig&) const = default;
};

struct AutoShapeOptions {
    bool line = true;
    bool curve = true;
    bool circle = true;
    bool triangle = true;
    bool rectangle = true;
    bool quadrilateral = true;
    bool radical = true;
    bool rightAngleL = true;
    bool operator==(const AutoShapeOptions&) const = default;
};

struct GeometryGestureOptions {
    bool angleArc = true;
    bool rightAngle = true;
    bool freehandArrow = true;
    bool attachArrowhead = true;
    bool dividerDot = true;
    bool edgeMarks = true;
    bool holdEdgeMenu = true;
    bool operator==(const GeometryGestureOptions&) const = default;
};

struct SmartGuideOptions {
    bool enabled = true;
    bool snapKeyPoints = true;
    bool orthoPerpGuides = true; // horizontal, vertical y 45°
    bool alignXY = true;
    bool restOnShapes = false; // una figura se apoya en los lados de otra y toma su inclinación
    int restStrength = 1;      // 0 suave, 1 normal, 2 fuerte
    bool parallelGuides = true; // según otra línea: paralela, perpendicular y prolongación
    bool operator==(const SmartGuideOptions&) const = default;
};

enum class TabletAction : int {
    None = 0,
    Undo,
    Redo,
    Pen,
    Highlighter,
    Eraser,
    HoldEraser,
    LastWriteTool,
    RightClickMenu,
    Lasso,
    Select,
    Shapes,
    Polyline,
    Hand,
    Laser,
    NextPage = 17, // el 15 y el 16 fueron acciones que ya no existen; el número se guarda en los ajustes
    PrevPage
};
inline bool isTabletAction(int raw) {
    return raw >= int(TabletAction::None) && raw <= int(TabletAction::PrevPage)
        && (raw <= int(TabletAction::Laser) || raw >= int(TabletAction::NextPage));
}

enum class ToolbarDockMode : int {
    Top = 0,
    Left = 1,
    Float = 2,
    Right = 3
};

enum class ShapeFamily : int {
    None = 0,
    Triangle,
    Quad,
    Circle,
    Polygon,
    Solid3D
};

enum class LinePattern {
    Solid,
    Dashed,
    Dotted,
    Arrow,
    DoubleArrow,
    Dimension // Cota de medida: |——   ——| con topes en extremos y hueco central
};

enum class LineEnding { None, Arrow, DoubleArrow };

enum class BackgroundTemplate {
    Blank,
    Grid,
    Dots,
    Ruled,
    Engineering, // Milimetrado 5x5
    Isometric,   // Malla isométrica 30° para sólidos 3D
    Cornell,     // Apuntes Cornell (columna izquierda + rayado + resumen)
    TwoColumn,   // Dos columnas (enunciado | desarrollo) con cuadrícula suave
    School,      // Hoja escolar con encabezado doble y margen izquierdo
    // De hoja entera: ver engine/PageTemplates.h. El número se guarda en el archivo: agregar solo al final.
    Schedule,
    WeekPlan,
    CornellNotes,
    ClassBoard,
    TodoList,
    Flashcards
};
inline constexpr BackgroundTemplate kLastBackgroundTemplate = BackgroundTemplate::Flashcards;
// Desde aquí, plantillas del usuario: ver engine/UserTemplates.h.
inline constexpr int kUserTemplateBase = 1 << 30;
inline constexpr bool isUserTemplate(BackgroundTemplate tpl) { return int(tpl) >= kUserTemplateBase; }
inline constexpr bool isValidBackground(int value) {
    return (value >= 0 && value <= int(kLastBackgroundTemplate)) || value >= kUserTemplateBase;
}

enum class PageFormat {
    Infinite = 0,
    A4 = 1,
    Slide16x9 = 2,
    A4Landscape = 3,
    A5 = 4,
    Letter = 5,
    A5Landscape = 6,
    LetterLandscape = 7,
    Legal = 8,
    LegalLandscape = 9,
    Square = 10,
    Tablet = 11, // llena una tableta 16:10
    TabletPortrait = 12
};

enum class ThemeId {
    DarkBoard,
    GreenBoard,
    PaperLight,
    PaperCream
};

enum class DocumentKind {
    Notebook = 0,
    Board = 1,
    QuickNote = 2,
    Presentation = 3
};

// Fondo opcional por página/diapositiva: color sólido o degradado lineal de 2 paradas.
struct PageBackdrop {
    QColor solidColor;
    QColor gradientEndColor;
    double gradientAngleDeg = 135.0;
    bool isValid() const { return solidColor.isValid(); }
    bool operator==(const PageBackdrop&) const = default;
};

// Propiedades de caja de texto estilo Canva (ver engine/TextEngine.h).
enum class TextAlign : uint8_t { Left = 0, Center = 1, Right = 2 };
enum class TextListKind : uint8_t { None = 0, Bullet = 1, Numbered = 2 };
enum class TextEffect : uint8_t {
    None = 0,
    Shadow = 1,
    Outline = 2,
    Retro3D = 3,
    Neon = 4,
    Pill = 5
};

struct CoverStyle {
    int colorIndex = -1; // -1 = automático; 0..7 = color elegido
    int iconIndex = 0;   // 0 = sin ícono; 1..7 = ícono editorial de portada
    QString designId;    // vacío = lisa; "onda", "geo", "atomo", "noche", "hojas", "rayas", "gato", "etiq"
};

struct NewDocumentSpec {
    DocumentKind kind = DocumentKind::Notebook;
    QString title;
    ThemeId theme = ThemeId::DarkBoard;
    BackgroundTemplate tpl = BackgroundTemplate::Grid;
    PageFormat format = PageFormat::A4;
    double templateScale = 1.0;
    CoverStyle cover;
    QString folderRelativePath; // vacío = raíz (preparado para futura fase de Carpetas)
    bool ephemeralIfEmpty = false;
    QColor customBackground;
    QStringList tagIds;
};

// El azul de todo lo que Finily dibuja encima de la hoja: selección, guías, lazo, borrador.
inline constexpr QColor kMarkBlue{10, 132, 255};

struct ThemeConfig {
    ThemeId id;
    QString name;
    QColor background;
    QColor patternColor;
    QColor uiSurface;
    QColor uiBorder;
    QColor uiText;
    QColor uiMuted;
    QColor defaultInk;
    bool isDark;
};

struct PageLayer {
    QString id;
    QString name;
    bool visible = true;
    bool locked = false;
    double opacity = 1.0;
};

struct Stroke {
    QString id;
    ToolType tool = ToolType::Pen;
    QColor color = QColor("#f8fafc");
    double size = 2.6;
    double opacity = 1.0;
    LinePattern linePattern = LinePattern::Solid;
    PressureProfile pressureProfile = PressureProfile::Light;
    PressureCurve pressureCurve;      // solo se usa si pressureProfile == Custom
    double pressureSensitivity = 0.5; // 0.0 (sin presión) .. 1.0 (máxima intensidad)
    bool hasHardwarePressure = false;
    bool downstrokeContrast = false;
    bool fluid = false; // Pluma actual: curva por puntos medios y grosor directo (FluidPen). false = pluma antigua
    int tipStyle = 0; // Lápiz: 0=Bolígrafo, 1=Pluma, 2=Lápiz grafito, 3=Tiza | Resaltador: 0=Biselado, 1=Redondo, 2=Recto
    QVector<StrokePoint> points;
    // Resaltado recortado con el borrador: `points` es su borde y aquí empieza cada contorno (el
    // primero el exterior, los demás huecos). Vacío = trazo normal.
    QVector<int> contours;
    QRectF bounds;
    QString groupId;
    int step = 0; // en qué paso aparece a los alumnos; 0 = desde el principio
    QString layerId;
    mutable QPainterPath cachedPath;
    mutable QPointF cachedOrigin;
    mutable quint64 cachedShapeHash = 0;
};

struct ShapeAttachment {
    int vertex = 0;
    QString targetId;
    int edge = 0;
    double position = 0;
};

struct ShapeItem {
    QString id;
    ShapeKind kind = ShapeKind::Line;
    QColor color = QColor("#f8fafc");
    double size = 2.6;
    double opacity = 1.0;
    LinePattern linePattern = LinePattern::Solid;
    LineEnding lineEnding = LineEnding::None;
    QString label;
    /**
     * Control vertices in world space:
     * - Line:      [start, end]
     * - Circle:    [center, rimPoint]
     * - Ellipse:   [topLeft, bottomRight]
     * - Rectangle: [topLeft, bottomRight]
     * - Triangle:  [v0, v1, v2]
     * - Radical:   [baseLeft, roofLeft, roofRight]
     *              (baseLeft = bottom-left of check hook, roofLeft = top-left corner of roof,
     *               roofRight = right end of horizontal roof — drag roofRight to extend!)
     * - Polyline:  [v0, v1, ..., vN]
     * - Arc / Sector / AngleMarker: [center, first ray end, second ray end]
     * - ShadedRegion: start point followed by triples [control1, control2, end].
     */
    QVector<QPointF> vertices;
    bool closed = false;
    QRectF bounds;
    ShadePattern shadePattern = ShadePattern::Soft;
    int shadeLayer = 0; // 0 = base, 1..2 = capas superpuestas (desplazadas/alternadas)
    QVector<int> shadeContourStarts; // Offsets of additional subpaths in vertices.
    QString groupId;
    int step = 0; // en qué paso aparece a los alumnos; 0 = desde el principio
    QVector<ShapeAttachment> attachments;
    bool attachmentsKnown = false;
    QHash<QString, int> shadeBoundary;
    QPointF shadeProbe;
    bool shadeVisible = true;
    bool locked = false;
    bool baseLayer = false; // Diseño base de la diapositiva: ignorado por Borrador/Lazo en Modo Clase
    int solidKind = 0; // Para ShapeKind::Solid3D: 0=Cubo,1=Prisma,2=Cilindro,3=Cono,4=Esfera,5=Pirámide,6=Tetraedro,7=Octaedro,8=TroncoCono,9=TroncoPirámide,10=Semiesfera,11=Caja
    double dimensionGap = -1.0; // Para LinePattern::Dimension: semiancho del hueco central (< 0 = automático)
    int shapeVariant = -1; // Variante explícita (p.ej. Triángulo: 0=Libre, 1=Isósceles, 2=Rectángulo, 3=Equilátero)
    bool fromShapeTool = false; // true = creado desde herramienta Figuras (p.ej. Rectángulo con relleno configurable)
    QColor fillColor;           // Relleno propio del Rectángulo de Figuras (inválido = sin relleno)
    double fillOpacity = 0.22;  // Opacidad del relleno propio [0.05..1.0]
    QString layerId;
};

enum class SmartGuideKind : uint8_t {
    Align = 0,        // Alineación de bordes / centros entre objetos
    PageCenter = 1,   // Centro o margen de hoja/diapositiva
    PointSnap = 2,    // Absorción a vértice / punto medio / contorno
    Intersection = 3, // Intersección exacta de dos segmentos (×)
    Angle = 4,        // Ángulo estándar (0°/45°/90°/135°) o perpendicular (⊥ 90°)
    Parallel = 5,     // Paralela (∥) a una arista o diagonal existente
    ReferenceEdge = 6,// Resaltado sutil sobre la arista de referencia (∥ / ⊥ / =)
    Spacing = 7,      // Cota de espaciado equidistante (↔ / ↕) estilo Canva/Figma
    Extension = 8,    // Prolongación colineal de una recta o arista existente
    EqualSize = 9     // Igualdad de longitud (=) o proporción 1:1
};

struct SmartGuide {
    QPointF a;
    QPointF b;
    QString label;
    bool isAngleGuide = false;
    SmartGuideKind kind = SmartGuideKind::Align;
};

struct ImageItem {
    QString id;
    QRectF rect;             // World-space position and size
    QImage image;            // Rendered bitmap (pasted screenshot or PDF page)
    bool isPdfPage = false;  // PDF pages stay anchored on background layer below ink
    int pdfPageIndex = -1;
    QString pdfSourcePath;
    QString groupId;
    int step = 0; // en qué paso aparece a los alumnos; 0 = desde el principio
    bool locked = false;
    bool baseLayer = false; // Parte del diseño base de la diapositiva
    double opacity = 1.0;
    QByteArray animatedBytes; // Bytes originales si es WebP animado o GIF (vacío = estático)
    bool animatedPaused = false;
    bool isSticker = false;
    QString stickerSourcePath;
    bool flippedH = false;
    double rotationDeg = 0.0;
    bool rounded = false; // esquinas redondas
    // PNG con el que se abrió, para guardarlo tal cual; solo vale mientras pngKey sea image.cacheKey().
    QByteArray pngBytes;
    qint64 pngKey = 0;
    QString layerId;
};

struct TextItem {
    QString id;
    QPointF pos;              // Top-left anchor in world space (sin rotar)
    QString text;
    QColor color = QColor("#f8fafc");
    double fontSize = 22.0;   // World pixels
    QRectF bounds;            // AABB en mundo (incluye rotación y efectos)
    QString groupId;
    int step = 0; // en qué paso aparece a los alumnos; 0 = desde el principio
    bool locked = false;
    int fontFamilyIndex = 0;  // 0..9 (FontCatalog): 0=Inter, 1=Caveat, 2=JetBrains Mono
    bool bold = false;
    bool italic = false;

    // Caja y estilo estilo Canva (todos con valor por defecto retrocompatible).
    bool baseLayer = false;      // Protegida frente a Borrador/Lazo en Modo Clase
    double wrapWidth = 0.0;      // <= 0: ancho automático; > 0: word-wrap real
    double rotationDeg = 0.0;    // Rotación alrededor del centro de la caja lógica
    double lineHeight = 1.22;    // Multiplicador de interlineado
    double letterSpacing = 0.0;  // Espaciado porcentual (-5..30 %)
    TextAlign align = TextAlign::Left;
    TextListKind listKind = TextListKind::None;
    TextEffect effect = TextEffect::None;
    QColor effectColor;          // Inválido = color calculado con buen contraste
    bool isLatex = false;        // true = renderizado vectorial TeX (MathRenderEngine)
    bool isCalcResult = false;   // true = resultado automático de la calculadora inteligente
    QStringList calcSourceStrokeIds; // Trazos de la expresión y del "=" que generaron este resultado
    QString layerId;
};

// Marcador de apunte enlazado (① en la lámina origen ↔ ① · ↩ Volver en la hoja de apuntes).
struct NoteAnchor {
    QString id;
    int number = 1;
    QRectF rect;
    QString targetPageId;
    QString targetAnchorId;
    QColor color{"#3B82F6"};
    bool isReturn = false;
    QString label;
};

struct DocumentSnapshot {
    QVector<Stroke> strokes;
    QVector<ShapeItem> shapes;
    QVector<ImageItem> images;
    QVector<TextItem> texts;
    QVector<NoteAnchor> noteAnchors;
    QVector<PageLayer> layers;
    QString activeLayerId;
    QVector<QRectF> scenes;
};

struct Viewport {
    double x = 0.0;     // Screen X offset: screenX = worldX * zoom + x
    double y = 0.0;     // Screen Y offset: screenY = worldY * zoom + y
    double zoom = 1.0;  // [0.2, 20.0]
    bool operator==(const Viewport&) const = default;
};

struct PageData {
    QVector<Stroke> strokes;
    QVector<ShapeItem> shapes;
    QVector<ImageItem> images;
    QVector<TextItem> texts;
    Viewport viewport;
    std::optional<BackgroundTemplate> background;
    std::optional<PageBackdrop> backdrop; // Fondo sólido/degradado de la diapositiva
    QString title;                        // Nombre opcional: abre un tema en el Índice
    bool marked = false;                  // Tiene la cinta puesta
    QString id;                           // ID estable para enlazar hojas de apuntes
    QVector<NoteAnchor> noteAnchors;      // Pines ① y enlaces de retorno ↩
    QString notesSourcePageId;            // Si esta página es hoja de apuntes de otra, su PageData::id
    QRectF notesSheetRect;                // Tamaño fijo de hoja (igual al PDF origen) para que no sea pizarra infinita
    QVector<PageLayer> layers;            // Vacío = una única capa implícita (retrocompatible)
    QString activeLayerId;
    QVector<QRectF> scenes; // partes de la hoja por las que va la clase, en su orden
    QVector<int> shownSteps; // pasos ya mostrados, en orden; no se guarda
    int shownRun = 0;        // a qué clase corresponden: en la siguiente ya no cuentan
};

struct NotebookSession {
    QString id;
    QString filePath;
    QVector<PageData> pages;
    int currentPageIndex = 0;
    ThemeId themeId = ThemeId::DarkBoard;
    BackgroundTemplate tpl = BackgroundTemplate::Dots;
    PageFormat pageFormat = PageFormat::Infinite;
    DocumentKind docKind = DocumentKind::Notebook;
    double templateScale = 1.0;
    CoverStyle cover;
    QColor customBackground;
    bool ephemeralIfEmpty = false;
    QString pendingTitle;
    bool dirty = false;
    std::shared_ptr<void> history; // deshacer y rehacer de este documento; solo en memoria, nunca al disco
};

inline ThemeConfig getThemeConfig(ThemeId id) {
    switch (id) {
        case ThemeId::DarkBoard:
            return {
                ThemeId::DarkBoard, "Pizarra Oscura",
                QColor("#16181d"), QColor(255, 255, 255, 10),
                QColor(28, 31, 38, 232), QColor(255, 255, 255, 28),
                QColor("#f3f4f6"), QColor("#9ca3af"),
                QColor("#f8fafc"), true
            };
        case ThemeId::GreenBoard:
            return {
                ThemeId::GreenBoard, "Pizarra Academia",
                QColor("#132a23"), QColor(255, 255, 255, 10),
                QColor(18, 43, 36, 235), QColor(255, 255, 255, 32),
                QColor("#ecfdf5"), QColor("#94b8ac"),
                QColor("#f8fafc"), true
            };
        case ThemeId::PaperLight:
            return {
                ThemeId::PaperLight, "Papel Blanco",
                QColor("#ffffff"), QColor(59, 130, 246, 72),
                QColor(255, 255, 255, 238), QColor(15, 23, 42, 28),
                QColor("#0f172a"), QColor("#64748b"),
                QColor("#1d4ed8"), false
            };
        case ThemeId::PaperCream:
            return {
                ThemeId::PaperCream, "Papel Crema",
                QColor("#f8f4e8"), QColor(120, 98, 68, 42),
                QColor(252, 249, 240, 238), QColor(100, 82, 54, 36),
                QColor("#292524"), QColor("#78716c"),
                QColor("#1c1917"), false
            };
    }
    return getThemeConfig(ThemeId::DarkBoard);
}

inline ThemeConfig effectiveThemeConfig(ThemeId id, const QColor& customBg) {
    ThemeConfig cfg = getThemeConfig(id);
    if (!customBg.isValid())
        return cfg;
    cfg.background = customBg;
    const double lum = 0.299 * customBg.red() + 0.587 * customBg.green() + 0.114 * customBg.blue();
    cfg.isDark = lum < 140.0;
    cfg.patternColor = cfg.isDark ? QColor(255, 255, 255, 10) : QColor(15, 23, 42, 16);
    cfg.defaultInk = cfg.isDark ? QColor("#f8fafc") : QColor("#0f172a");
    return cfg;
}

inline QVector<QColor> getPaletteForTheme(bool isDark) {
    if (isDark) {
        return {
            QColor("#f8fafc"), // Blanco tiza
            QColor("#fde047"), // Amarillo academia
            QColor("#38bdf8"), // Celeste
            QColor("#f87171"), // Rojo coral
            QColor("#4ade80"), // Verde menta
            QColor("#c084fc"), // Lila
            QColor("#fb923c"), // Naranja
        };
    }
    return {
        QColor("#0f172a"), // Negro tinta
        QColor("#1d4ed8"), // Azul lapicero (Xournal style)
        QColor("#dc2626"), // Rojo
        QColor("#16a34a"), // Verde
        QColor("#9333ea"), // Morado
        QColor("#ea580c"), // Naranja
        QColor("#ca8a04"), // Amarillo oscuro
    };
}

} // namespace finily
