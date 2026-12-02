#include "engine/MathRenderEngine.h"

#include "core/formula.h"
#include "core/parser.h"
#include "graphic_qt.h"
#include "microtex.h"
#include "render/builder.h"

#include <QByteArray>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHash>
#include <QMutexLocker>
#include <QPainter>
#include <QRecursiveMutex>
#include <QStringList>

#include <cmath>
#include <exception>
#include <list>
#include <memory>
#include <string>

static void initMicroTexResources() {
    Q_INIT_RESOURCE(microtex_res);
}

namespace finily {
namespace {

constexpr std::size_t kMaxCacheEntries = 128;
constexpr double kValidationFontSizePx = 24.0;

struct CacheKey {
    QString latex;
    qint64 fontSizeMilliPx = 0;
    bool displayStyle = true;

    bool operator==(const CacheKey& other) const noexcept {
        return fontSizeMilliPx == other.fontSizeMilliPx && displayStyle == other.displayStyle &&
               latex == other.latex;
    }
};

inline size_t qHash(const CacheKey& key, size_t seed = 0) noexcept {
    return qHashMulti(seed, key.latex, key.fontSizeMilliPx, key.displayStyle);
}

struct CacheEntry {
    CacheKey key;
    std::shared_ptr<microtex::Render> render;
};

struct RendererState {
    QRecursiveMutex mutex;
    bool initialized = false;
    bool qtFontRegistered = false;
    std::string defaultMathFontName;
    std::list<CacheEntry> lruList;
    QHash<CacheKey, std::list<CacheEntry>::iterator> cacheIndex;
};

RendererState& rendererState() {
    static RendererState state;
    return state;
}

void setError(QString* errorOut, const QString& message) {
    if (errorOut != nullptr) {
        *errorOut = message;
    }
}

void clearError(QString* errorOut) {
    if (errorOut != nullptr) {
        errorOut->clear();
    }
}

void ensureQtFontRegistered(RendererState& state) {
    if (state.qtFontRegistered || QGuiApplication::instance() == nullptr) {
        return;
    }
    const QString otfResPath = QStringLiteral(":/microtex/res/lm-math/latinmodern-math.otf");
    const int fontId = QFontDatabase::addApplicationFont(otfResPath);
    if (fontId >= 0) {
        const QStringList families = QFontDatabase::applicationFontFamilies(fontId);
        if (!families.isEmpty()) {
            microtex::TextLayout_qt::setFallbackFontFamily(families.first().toStdString());
        }
    }
    state.qtFontRegistered = true;
}

bool checkLatexStructure(const std::string& utf8, QString* errorOut) {
    int braceDepth = 0;
    for (std::size_t i = 0; i < utf8.size(); ++i) {
        const char ch = utf8[i];
        if (ch == '\\') {
            if (i + 1 >= utf8.size()) {
                setError(errorOut, QStringLiteral("LaTeX formula ends with a dangling backslash"));
                return false;
            }
            ++i;
            continue;
        }
        if (ch == '%') {
            while (i < utf8.size() && utf8[i] != '\n' && utf8[i] != '\r') {
                ++i;
            }
            continue;
        }
        if (ch == '{') {
            ++braceDepth;
        } else if (ch == '}') {
            --braceDepth;
            if (braceDepth < 0) {
                setError(errorOut, QStringLiteral("Unmatched closing brace '}' in LaTeX formula"));
                return false;
            }
        }
    }
    if (braceDepth != 0) {
        setError(errorOut, QStringLiteral("Unclosed opening brace '{' in LaTeX formula"));
        return false;
    }
    return true;
}

std::shared_ptr<microtex::Render> compileStrictRender(const QString& latex, double fontSizePx,
                                                      bool displayStyle, RendererState& state,
                                                      QString* errorOut) {
    if (latex.trimmed().isEmpty()) {
        setError(errorOut, QStringLiteral("LaTeX formula is empty"));
        return nullptr;
    }
    if (!std::isfinite(fontSizePx) || fontSizePx <= 0.0) {
        setError(errorOut, QStringLiteral("Invalid font size for LaTeX formula"));
        return nullptr;
    }

    const std::string utf8 = latex.toUtf8().toStdString();
    if (!checkLatexStructure(utf8, errorOut)) {
        return nullptr;
    }

    try {
        microtex::Formula formula;
        microtex::Parser parser(false, utf8, &formula, true);
        parser.parse();

        const float textSize = static_cast<float>(fontSizePx);
        const float lineSpace = textSize / 3.0f;
        const microtex::TexStyle style =
            displayStyle ? microtex::TexStyle::display : microtex::TexStyle::text;

        std::shared_ptr<microtex::Render> render(
            microtex::RenderBuilder()
                .setStyle(style)
                .setTextSize(textSize)
                .setMathFontName(state.defaultMathFontName)
                .setWidth({0.0f, microtex::UnitType::pixel}, microtex::Alignment::left)
                .setFillWidth(false)
                .setLineSpace({lineSpace, microtex::UnitType::pixel})
                .setForeground(microtex::black)
                .build(formula));

        if (!render || render->getWidth() < 0 || render->getHeight() < 0) {
            setError(errorOut, QStringLiteral("Failed to build LaTeX render layout"));
            return nullptr;
        }
        clearError(errorOut);
        return render;
    } catch (const std::exception& ex) {
        setError(errorOut, QString::fromUtf8(ex.what()));
        return nullptr;
    } catch (...) {
        setError(errorOut, QStringLiteral("Unknown error while parsing LaTeX formula"));
        return nullptr;
    }
}

std::shared_ptr<microtex::Render> getOrCompileCached(const QString& latex, double fontSizePx,
                                                       bool displayStyle, RendererState& state,
                                                       QString* errorOut) {
    if (latex.trimmed().isEmpty()) {
        setError(errorOut, QStringLiteral("LaTeX formula is empty"));
        return nullptr;
    }
    if (!std::isfinite(fontSizePx) || fontSizePx <= 0.0) {
        setError(errorOut, QStringLiteral("Invalid font size for LaTeX formula"));
        return nullptr;
    }

    const CacheKey key{latex, static_cast<qint64>(std::llround(fontSizePx * 1000.0)), displayStyle};
    if (auto it = state.cacheIndex.find(key); it != state.cacheIndex.end()) {
        state.lruList.splice(state.lruList.begin(), state.lruList, it.value());
        clearError(errorOut);
        return it.value()->render;
    }

    auto render = compileStrictRender(latex, fontSizePx, displayStyle, state, errorOut);
    if (!render) {
        return nullptr;
    }

    if (state.cacheIndex.size() >= static_cast<qsizetype>(kMaxCacheEntries) &&
        !state.lruList.empty()) {
        const CacheKey& evictedKey = state.lruList.back().key;
        state.cacheIndex.remove(evictedKey);
        state.lruList.pop_back();
    }

    state.lruList.push_front(CacheEntry{key, render});
    state.cacheIndex.insert(key, state.lruList.begin());
    return render;
}

class PainterSaveGuard {
public:
    explicit PainterSaveGuard(QPainter& painter) : m_painter(painter) { m_painter.save(); }
    ~PainterSaveGuard() { m_painter.restore(); }

    PainterSaveGuard(const PainterSaveGuard&) = delete;
    PainterSaveGuard& operator=(const PainterSaveGuard&) = delete;

private:
    QPainter& m_painter;
};

} // namespace

bool initMathRenderer(QString* errorOut) {
    RendererState& state = rendererState();
    QMutexLocker locker(&state.mutex);

    try {
        initMicroTexResources();

        if (state.initialized) {
            ensureQtFontRegistered(state);
            clearError(errorOut);
            return true;
        }

        if (microtex::MicroTeX::isInited()) {
            const auto names = microtex::MicroTeX::mathFontNames();
            if (!names.empty()) {
                state.defaultMathFontName = names.front();
            }
            ensureQtFontRegistered(state);
            state.initialized = true;
            clearError(errorOut);
            return true;
        }

        const QString clmResPath = QStringLiteral(":/microtex/res/lm-math/latinmodern-math.clm2");
        const QString otfResPath = QStringLiteral(":/microtex/res/lm-math/latinmodern-math.otf");

        QFile clmFile(clmResPath);
        if (!clmFile.open(QIODevice::ReadOnly)) {
            setError(errorOut, QStringLiteral("Cannot open embedded MicroTeX CLM2 resource"));
            return false;
        }
        const QByteArray clmBytes = clmFile.readAll();
        if (clmBytes.isEmpty()) {
            setError(errorOut, QStringLiteral("Embedded MicroTeX CLM2 resource is empty"));
            return false;
        }

        ensureQtFontRegistered(state);

        microtex::FontSrcData mathSrc(
            static_cast<std::size_t>(clmBytes.size()),
            reinterpret_cast<const microtex::u8*>(clmBytes.constData()),
            otfResPath.toStdString());
        const microtex::FontMeta meta = microtex::MicroTeX::init(mathSrc);
        if (!meta.isValid()) {
            setError(errorOut, QStringLiteral("Invalid embedded MicroTeX math font metadata"));
            return false;
        }

        state.defaultMathFontName = meta.name;
        microtex::PlatformFactory::registerFactory(
            "qt", std::make_unique<microtex::PlatformFactory_qt>());
        microtex::PlatformFactory::activate("qt");
        microtex::MicroTeX::setRenderGlyphUsePath(true);

        state.initialized = true;
        clearError(errorOut);
        return true;
    } catch (const std::exception& ex) {
        setError(errorOut, QString::fromUtf8(ex.what()));
        return false;
    } catch (...) {
        setError(errorOut, QStringLiteral("Unknown error initializing MicroTeX renderer"));
        return false;
    }
}

bool validateLatexFormula(const QString& latex, QString* errorOut) {
    RendererState& state = rendererState();
    QMutexLocker locker(&state.mutex);

    if (!initMathRenderer(errorOut)) {
        return false;
    }

    auto render =
        compileStrictRender(latex, kValidationFontSizePx, true, state, errorOut);
    if (!render || (render->getWidth() <= 0 && render->getHeight() <= 0)) {
        if (errorOut != nullptr && errorOut->isEmpty()) {
            setError(errorOut, QStringLiteral("LaTeX formula produced an empty layout"));
        }
        return false;
    }
    return true;
}

QSizeF measureLatexFormula(const QString& latex, double fontSizePx, bool displayStyle) {
    RendererState& state = rendererState();
    QMutexLocker locker(&state.mutex);

    if (!initMathRenderer(nullptr)) {
        return {};
    }

    auto render = getOrCompileCached(latex, fontSizePx, displayStyle, state, nullptr);
    if (!render) {
        return {};
    }

    const int w = render->getWidth();
    const int h = render->getHeight();
    if (w <= 0 || h <= 0) {
        return {};
    }
    // Render::getWidth()/getHeight() truncan a int; +1.0 px evita recorte en el borde derecho/inferior.
    return QSizeF(static_cast<double>(w) + 1.0, static_cast<double>(h) + 1.0);
}

bool drawLatexFormula(QPainter& painter, const QPointF& topLeft, const QString& latex,
                      double fontSizePx, const QColor& color, bool displayStyle,
                      QString* errorOut) {
    if (!painter.isActive()) {
        setError(errorOut, QStringLiteral("Target QPainter is not active"));
        return false;
    }
    if (!std::isfinite(topLeft.x()) || !std::isfinite(topLeft.y())) {
        setError(errorOut, QStringLiteral("Non-finite topLeft position"));
        return false;
    }
    if (!color.isValid()) {
        setError(errorOut, QStringLiteral("Invalid color"));
        return false;
    }

    RendererState& state = rendererState();
    QMutexLocker locker(&state.mutex);

    if (!initMathRenderer(errorOut)) {
        return false;
    }

    auto render = getOrCompileCached(latex, fontSizePx, displayStyle, state, errorOut);
    if (!render) {
        return false;
    }

    if (render->getWidth() <= 0 || render->getHeight() <= 0) {
        setError(errorOut, QStringLiteral("LaTeX formula produced an empty layout"));
        return false;
    }

    if (color.alpha() == 0) {
        clearError(errorOut);
        return true;
    }

    try {
        const QColor rgb = color.toRgb();
        const microtex::color fg =
            microtex::argb(rgb.alpha(), rgb.red(), rgb.green(), rgb.blue());
        render->setForeground(fg);

        PainterSaveGuard guard(painter);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.translate(topLeft);
        microtex::Graphics2D_qt g2(&painter);
        render->draw(g2, 0, 0);

        clearError(errorOut);
        return true;
    } catch (const std::exception& ex) {
        setError(errorOut, QString::fromUtf8(ex.what()));
        return false;
    } catch (...) {
        setError(errorOut, QStringLiteral("Unknown error while drawing LaTeX formula"));
        return false;
    }
}

std::size_t mathRendererCacheSize() {
    RendererState& state = rendererState();
    QMutexLocker locker(&state.mutex);
    return static_cast<std::size_t>(state.cacheIndex.size());
}

void clearMathRendererCache() {
    RendererState& state = rendererState();
    QMutexLocker locker(&state.mutex);
    state.cacheIndex.clear();
    state.lruList.clear();
}

} // namespace finily
