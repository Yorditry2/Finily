#include "MathOcrEngine.h"

#include "MathRenderEngine.h"
#include "CachedFormulaDecoder.h"
#include "OnnxRuntimeLoader.h"
#include "core/Utils.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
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
#include <cstring>
#include <limits>
#include <vector>

namespace finily {
namespace {

constexpr int kDefaultImageSize = 384;
constexpr int kMaxGeneratedTokens = 256;
constexpr int kFastMaxGeneratedTokens = 64;
constexpr int kBeamWidth = 2;
constexpr int kMaxCandidates = 4;
constexpr int kModelAlternatives = 2;
constexpr int kLineImageSize = 448;   // lado de la imagen de TexTeller
constexpr double kMaxGapRatio = 0.8;  // hueco máximo entre símbolos, en altos de letra
constexpr double kLengthPenaltyAlpha = 0.6;
constexpr int kMaxExtraStepsAfterFirstEos = 2;
constexpr float kAdaptiveBeamSplitMargin = 1.8f;
constexpr float kLogitExpCutoff = 18.0f;

// Tabla inversa oficial de bytes_to_unicode() (GPT-2 / RoBERTa / TrOCR ByteLevel BPE).
const std::array<int16_t, 512>& byteLevelUnicodeToByteTable() {
    static const std::array<int16_t, 512> table = [] {
        std::array<int16_t, 512> t;
        t.fill(-1);
        std::array<bool, 256> direct{};
        for (int b = int('!'); b <= int('~'); ++b)
            direct[size_t(b)] = true;
        for (int b = 0xA1; b <= 0xAC; ++b)
            direct[size_t(b)] = true;
        for (int b = 0xAE; b <= 0xFF; ++b)
            direct[size_t(b)] = true;

        int n = 0;
        for (int b = 0; b < 256; ++b) {
            const int cp = direct[size_t(b)] ? b : (256 + n++);
            t[size_t(cp)] = static_cast<int16_t>(b);
        }
        return t;
    }();
    return table;
}

bool fileNonEmpty(const QString& path) {
    const QFileInfo fi(path);
    return fi.exists() && fi.isFile() && fi.size() > 0;
}

bool readJsonFile(const QString& path, QJsonObject& outObj, QString* errorOut = nullptr) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("No se pudo abrir %1").arg(path);
        return false;
    }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut)
            *errorOut = QStringLiteral("JSON inválido en %1: %2").arg(path, pe.errorString());
        return false;
    }
    outObj = doc.object();
    return true;
}

bool isRecognizableInkTool(ToolType tool) {
    return tool != ToolType::Highlighter && tool != ToolType::Laser;
}

bool isAsciiAlpha(QChar ch) {
    const ushort u = ch.unicode();
    return (u >= u'a' && u <= u'z') || (u >= u'A' && u <= u'Z');
}

bool isTextOrEnvCommand(const QString& cmd) {
    return cmd == QLatin1String("\\text") || cmd == QLatin1String("\\mathrm")
           || cmd == QLatin1String("\\mathbf") || cmd == QLatin1String("\\mathit")
           || cmd == QLatin1String("\\mathsf") || cmd == QLatin1String("\\mathtt")
           || cmd == QLatin1String("\\operatorname") || cmd == QLatin1String("\\begin")
           || cmd == QLatin1String("\\end");
}

// Elimina `\left.` y `\right.` huérfanos o desbalanceados preservando pares válidos (p.ej. `\left. f \right|`).
QString cleanOrphanedLeftRight(const QString& s) {
    if (!s.contains(QLatin1String("\\left")) && !s.contains(QLatin1String("\\right")))
        return s;

    struct TokenSpan {
        qsizetype pos = 0;
        qsizetype len = 0;
        bool isDot = false;
    };

    QVector<TokenSpan> leftStack;
    QVector<std::pair<qsizetype, qsizetype>> removals;
    const qsizetype n = s.size();

    for (qsizetype i = 0; i < n;) {
        if (s[i] != u'\\') {
            ++i;
            continue;
        }
        if (i + 1 >= n)
            break;
        if (!isAsciiAlpha(s[i + 1])) {
            i += 2;
            continue;
        }
        qsizetype j = i + 1;
        while (j < n && isAsciiAlpha(s[j]))
            ++j;
        const QStringView cmd = QStringView(s).sliced(i, j - i);
        if (cmd == QLatin1String("\\left") || cmd == QLatin1String("\\right")) {
            qsizetype k = j;
            while (k < n && s[k].isSpace())
                ++k;
            const bool isDot = (k < n && s[k] == u'.');
            const qsizetype spanLen = isDot ? (k + 1 - i) : (j - i);
            if (cmd == QLatin1String("\\left")) {
                leftStack.append({i, spanLen, isDot});
            } else {
                if (!leftStack.isEmpty()) {
                    leftStack.removeLast();
                } else {
                    removals.append({i, spanLen});
                }
            }
            i = isDot ? (k + 1) : j;
        } else {
            i = j;
        }
    }

    for (const TokenSpan& unmatched : leftStack) {
        removals.append({unmatched.pos, unmatched.len});
    }

    if (removals.isEmpty())
        return s;

    std::sort(removals.begin(), removals.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    QString out = s;
    for (const auto& [pos, len] : removals)
        out.replace(pos, len, QStringLiteral(" "));
    return out;
}

// Si faltan llaves de cierre `}` al final de una expresión simple, las completa,
// y descarta llaves `}` sobrantes cuando la profundidad bajaría de cero.
QString balanceClosingBraces(const QString& s) {
    int depth = 0;
    QString out;
    out.reserve(s.size() + 4);
    const qsizetype n = s.size();
    for (qsizetype i = 0; i < n; ++i) {
        const QChar ch = s[i];
        if (ch == u'\\') {
            out.append(ch);
            if (i + 1 < n)
                out.append(s[++i]);
            continue;
        }
        if (ch == u'{') {
            ++depth;
            out.append(ch);
        } else if (ch == u'}') {
            if (depth > 0) {
                --depth;
                out.append(ch);
            }
        } else {
            out.append(ch);
        }
    }
    if (depth > 0 && depth <= 6)
        out.append(QString(depth, u'}'));
    return out;
}

bool isOperandEdgeChar(QChar ch) {
    return ch.isDigit() || isAsciiAlpha(ch) || ch == u')' || ch == u']' || ch == u'}'
           || ch == u'(' || ch == u'[' || ch == u'{' || ch == u'\\';
}

QString replaceLatexTokenSafely(const QString& latex,
                                const QString& from,
                                bool fromIsCmd,
                                const QString& to,
                                bool toIsCmd) {
    const qsizetype n = latex.size();
    QString out;
    out.reserve(n + 16);
    bool replaced = false;

    for (qsizetype i = 0; i < n;) {
        const QChar ch = latex[i];
        if (ch == u'\\') {
            if (i + 1 < n && isAsciiAlpha(latex[i + 1])) {
                qsizetype j = i + 1;
                while (j < n && isAsciiAlpha(latex[j]))
                    ++j;
                const QString cmd = latex.mid(i, j - i);
                if (isTextOrEnvCommand(cmd)) {
                    out.append(cmd);
                    qsizetype k = j;
                    while (k < n && latex[k].isSpace()) {
                        out.append(latex[k]);
                        ++k;
                    }
                    if (k < n && latex[k] == u'{') {
                        int depth = 0;
                        while (k < n) {
                            const QChar c = latex[k];
                            out.append(c);
                            if (c == u'\\' && k + 1 < n) {
                                out.append(latex[k + 1]);
                                k += 2;
                                continue;
                            }
                            if (c == u'{')
                                ++depth;
                            else if (c == u'}') {
                                --depth;
                                if (depth == 0) {
                                    ++k;
                                    break;
                                }
                            }
                            ++k;
                        }
                    }
                    i = k;
                    continue;
                }
                if (fromIsCmd && cmd == from) {
                    out.append(to);
                    if (j < n && (isAsciiAlpha(latex[j]) || latex[j].isDigit()))
                        out.append(u' ');
                    replaced = true;
                } else {
                    out.append(cmd);
                }
                i = j;
            } else if (i + 1 < n) {
                out.append(latex.mid(i, 2));
                i += 2;
            } else {
                out.append(ch);
                ++i;
            }
            continue;
        }

        if (!fromIsCmd && ch == from[0]) {
            bool allow = true;
            if (from == QLatin1String("x") && to == QLatin1String("\\times")) {
                // Evitar convertir `x^{2}` o `x + 1` en `\times^{2}` o `\times + 1`:
                // solo proponer `\times` cuando `x` actúa entre operandos o está aislado.
                qsizetype prev = i - 1;
                while (prev >= 0 && latex[prev].isSpace())
                    --prev;
                qsizetype next = i + 1;
                while (next < n && latex[next].isSpace())
                    ++next;
                const bool standalone = (prev < 0 && next >= n);
                const bool hasScript = (next < n && (latex[next] == u'^' || latex[next] == u'_'));
                const bool betweenOperands = (prev >= 0 && next < n
                                              && isOperandEdgeChar(latex[prev])
                                              && isOperandEdgeChar(latex[next])
                                              && latex[next] != u')' && latex[next] != u']'
                                              && latex[next] != u'}');
                allow = !hasScript && (standalone || betweenOperands);
            }

            if (allow) {
                if (toIsCmd && !out.isEmpty() && out.back() == u'\\') {
                    out.append(ch);
                } else {
                    out.append(to);
                    if (toIsCmd && i + 1 < n && isAsciiAlpha(latex[i + 1]))
                        out.append(u' ');
                    replaced = true;
                }
                ++i;
                continue;
            }
        }

        out.append(ch);
        ++i;
    }

    if (!replaced)
        return {};
    return MathOcrEngine::cleanRecognizedLatex(out);
}

struct ConfusableRule {
    const char* from;
    const char* to;
    bool fromIsCmd;
    bool toIsCmd;
};

// Griego/operador -> Latino primero (mayor prioridad cuando el modelo sobre-predice griego),
// pares griegos altamente confusables (`\theta` <-> `\phi`/`\varphi`), seguido de Latino -> Griego.
constexpr std::array<ConfusableRule, 29> kConfusableRules = {{
    {"\\theta", "\\phi", true, true},
    {"\\theta", "\\varphi", true, true},
    {"\\vartheta", "\\phi", true, true},
    {"\\phi", "\\theta", true, true},
    {"\\varphi", "\\theta", true, true},
    {"\\phi", "\\varphi", true, true},
    {"\\varphi", "\\phi", true, true},
    {"\\emptyset", "\\phi", true, true},
    {"\\varnothing", "\\phi", true, true},
    {"\\alpha", "a", true, false},
    {"\\nu", "v", true, false},
    {"\\rho", "p", true, false},
    {"\\eta", "n", true, false},
    {"\\mu", "u", true, false},
    {"\\omega", "w", true, false},
    {"\\kappa", "k", true, false},
    {"\\gamma", "r", true, false},
    {"\\chi", "x", true, false},
    {"\\times", "x", true, false},
    {"a", "\\alpha", false, true},
    {"v", "\\nu", false, true},
    {"p", "\\rho", false, true},
    {"n", "\\eta", false, true},
    {"u", "\\mu", false, true},
    {"w", "\\omega", false, true},
    {"k", "\\kappa", false, true},
    {"r", "\\gamma", false, true},
    {"x", "\\times", false, true},
    {"x", "\\chi", false, true},
}};

QString sanitizeBiasTokenKey(const QString& tok) {
    QString k = tok;
    k.replace(u'\\', QStringLiteral("cmd_"));
    return k;
}

QString biasSettingsKey(const QString& fromToken, const QString& toToken) {
    return QStringLiteral("mathOcr/bias/%1__%2")
        .arg(sanitizeBiasTokenKey(fromToken), sanitizeBiasTokenKey(toToken));
}

// Clave de deduplicación visual: ignora espacios, llaves redundantes en scripts/fracciones
// de 1 carácter (`a^{n}` == `a^n`, `\frac a b` == `\frac{a}{b}`) y wrappers `\mathrm{...}` externos.
QString visualDedupKey(const QString& latex) {
    QString s = latex.trimmed();
    // Desenvolver un `\mathrm{...}` / `\mathit{...}` que envuelva toda la fórmula
    for (const QString& wrap : {QStringLiteral("\\mathrm{"), QStringLiteral("\\mathit{")}) {
        if (s.startsWith(wrap) && s.endsWith(u'}')) {
            int depth = 0;
            bool wrapsAll = true;
            for (qsizetype i = wrap.size() - 1; i < s.size(); ++i) {
                if (s[i] == u'\\' && i + 1 < s.size()) {
                    ++i;
                    continue;
                }
                if (s[i] == u'{')
                    ++depth;
                else if (s[i] == u'}') {
                    --depth;
                    if (depth == 0 && i + 1 < s.size()) {
                        wrapsAll = false;
                        break;
                    }
                }
            }
            if (wrapsAll && depth == 0) {
                s = s.mid(wrap.size(), s.size() - wrap.size() - 1).trimmed();
            }
        }
    }
    // Desenvolver `\mathrm{x}` / `\mathit{x}` de un solo carácter dentro de la fórmula
    static const QRegularExpression singleRmRe(
        QStringLiteral(R"(\\(?:mathrm|mathit)\{([A-Za-z0-9])\})"));
    s.replace(singleRmRe, QStringLiteral("\\1"));
    // Normalizar `\frac a b`, `\frac{a} b`, `\frac a {b}` -> `\frac{a}{b}`
    static const QRegularExpression bareFracRe(
        QStringLiteral(R"(\\frac\s*(?:\{([A-Za-z0-9])\}|([A-Za-z0-9]))\s*(?:\{([A-Za-z0-9])\}|([A-Za-z0-9]))(?![A-Za-z0-9]))"));
    s.replace(bareFracRe, QStringLiteral("\\frac{\\1\\2}{\\3\\4}"));
    // Normalizar `^{a}` / `_{a}` de 1 solo carácter a `^a` / `_a` solo para la clave de comparación
    static const QRegularExpression singleScriptBraceRe(
        QStringLiteral(R"(([\^_])\{([A-Za-z0-9])\})"));
    s.replace(singleScriptBraceRe, QStringLiteral("\\1\\2"));
    s.remove(u' ');
    return s;
}

// Detecta alternativas secundarias "ruido" (símbolos rarísimos ausentes en `primary` o choques de operadores).
bool isNoisyAlternative(const QString& cand, const QString& primary) {
    static const QStringList kRareCommands = {
        QStringLiteral("\\dagger"),   QStringLiteral("\\ddagger"),
        QStringLiteral("\\bot"),      QStringLiteral("\\top"),
        QStringLiteral("\\clubsuit"), QStringLiteral("\\spadesuit"),
        QStringLiteral("\\diamondsuit"), QStringLiteral("\\heartsuit"),
        QStringLiteral("\\bowtie"),   QStringLiteral("\\amalg"),
        QStringLiteral("\\wr"),       QStringLiteral("\\propto"),
    };
    for (const QString& cmd : kRareCommands) {
        if (cand.contains(cmd) && !primary.contains(cmd))
            return true;
    }
    // Evitar choques de operador binario sin sentido (`\times +`, `+\times`, `\cdot +`, etc.)
    static const QRegularExpression badOpClashRe(
        QStringLiteral(R"((?:\\times|\\cdot)\s*[+\-=]|[+\-=]\s*(?:\\times|\\cdot)(?![A-Za-z]))"));
    if (badOpClashRe.match(cand).hasMatch() && !badOpClashRe.match(primary).hasMatch())
        return true;
    return false;
}

// Aplica todas las conversiones Griego -> Latino presentes en `latex` (p.ej. `\alpha^{\eta}` -> `a^{n}`).
QString replaceAllGreekConfusables(const QString& latex) {
    QString cur = latex;
    int changes = 0;
    for (const ConfusableRule& rule : kConfusableRules) {
        if (!rule.fromIsCmd || rule.toIsCmd)
            continue;
        if (std::strcmp(rule.from, "\\times") == 0)
            continue;
        const QString next = replaceLatexTokenSafely(cur,
                                                     QString::fromLatin1(rule.from),
                                                     true,
                                                     QString::fromLatin1(rule.to),
                                                     false);
        if (!next.isEmpty() && next != cur) {
            cur = next;
            ++changes;
        }
    }
    return (changes >= 2) ? cur : QString();
}

// Calcula el sesgo neto aprendido del usuario a favor de convertir `fromLatex` -> `toLatex`.
int userPreferenceScoreForTransition(const QString& fromLatex, const QString& toLatex) {
    const QString targetKey = visualDedupKey(toLatex);
    if (targetKey.isEmpty() || targetKey == visualDedupKey(fromLatex))
        return 0;

    int bestBias = 0;
    for (const ConfusableRule& rule : kConfusableRules) {
        const QString alt = replaceLatexTokenSafely(fromLatex,
                                                    QString::fromLatin1(rule.from),
                                                    rule.fromIsCmd,
                                                    QString::fromLatin1(rule.to),
                                                    rule.toIsCmd);
        if (!alt.isEmpty() && visualDedupKey(alt) == targetKey) {
            bestBias = std::max(bestBias,
                                MathOcrEngine::confusableUserBias(QString::fromLatin1(rule.from),
                                                                  QString::fromLatin1(rule.to)));
        }
    }

    // También cubrir corrección combinada (p.ej. `\alpha^{\eta}` -> `a^{n}`)
    const QString combined = replaceAllGreekConfusables(fromLatex);
    if (!combined.isEmpty() && visualDedupKey(combined) == targetKey) {
        int sumBias = 0;
        for (const ConfusableRule& rule : kConfusableRules) {
            if (!rule.fromIsCmd || rule.toIsCmd || std::strcmp(rule.from, "\\times") == 0)
                continue;
            const QString fromStr = QString::fromLatin1(rule.from);
            if (fromLatex.contains(fromStr)) {
                sumBias += std::max(0, MathOcrEngine::confusableUserBias(fromStr, QString::fromLatin1(rule.to)));
            }
        }
        bestBias = std::max(bestBias, sumBias);
    }

    return bestBias;
}

// Prepara la imagen RGB para el encoder (targetW x targetH):
// - Preserva la geometría 1:1 con letterboxing blanco cuando la relación de aspecto no es extrema.
// - Para fórmulas muy anchas o muy altas, acota la relación de aspecto con padding blanco antes de escalar.
QImage prepareImageForEncoder(const QImage& rgb, int targetW, int targetH) {
    if (rgb.width() == targetW && rgb.height() == targetH)
        return rgb;

    const double srcW = double(rgb.width());
    const double srcH = double(rgb.height());
    const double aspect = srcW / std::max(1.0, srcH);

    // Si la relación de aspecto es moderada (hasta ~2.1:1), letterbox puro a cuadrado para no deformar letras.
    constexpr double kPureLetterboxMaxAspect = 2.1;
    // Para fórmulas muy largas, añadir margen vertical hasta relación ~2.4:1 para evitar aplastamiento extremo.
    constexpr double kBoundedMaxAspect = 2.4;

    QImage prepared = rgb;
    if (aspect >= (1.0 / kPureLetterboxMaxAspect) && aspect <= kPureLetterboxMaxAspect) {
        const QImage scaled = rgb.scaled(targetW, targetH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QImage canvas(targetW, targetH, QImage::Format_RGB888);
        canvas.fill(Qt::white);
        QPainter p(&canvas);
        const int ox = (targetW - scaled.width()) / 2;
        const int oy = (targetH - scaled.height()) / 2;
        p.drawImage(ox, oy, scaled);
        p.end();
        return canvas;
    }

    if (aspect > kBoundedMaxAspect) {
        const int paddedH = int(std::ceil(srcW / kBoundedMaxAspect));
        QImage padded(rgb.width(), paddedH, QImage::Format_RGB888);
        padded.fill(Qt::white);
        QPainter p(&padded);
        p.drawImage(0, (paddedH - rgb.height()) / 2, rgb);
        p.end();
        prepared = padded;
    } else if (aspect < (1.0 / kBoundedMaxAspect)) {
        const int paddedW = int(std::ceil(srcH / kBoundedMaxAspect));
        QImage padded(paddedW, rgb.height(), QImage::Format_RGB888);
        padded.fill(Qt::white);
        QPainter p(&padded);
        p.drawImage((paddedW - rgb.width()) / 2, 0, rgb);
        p.end();
        prepared = padded;
    }

    QImage scaled = prepared.scaled(targetW, targetH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (scaled.format() != QImage::Format_RGB888)
        scaled = scaled.convertToFormat(QImage::Format_RGB888);
    return scaled;
}

} // namespace

// --- MathOcrTokenizer ---

void MathOcrTokenizer::clear() {
    m_idToToken.clear();
    m_specialIds.clear();
    m_isByteLevel = true;
    m_padId = 0;
    m_bosId = 1;
    m_eosId = 2;
    m_unkId = 3;
}

bool MathOcrTokenizer::loadFromFile(const QString& filePath, QString* errorOut) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("No se pudo abrir tokenizer.json: %1").arg(filePath);
        return false;
    }
    return loadFromJson(f.readAll(), errorOut);
}

bool MathOcrTokenizer::loadFromJson(const QByteArray& jsonData, QString* errorOut) {
    clear();

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(jsonData, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut)
            *errorOut = QStringLiteral("tokenizer.json inválido: %1").arg(parseError.errorString());
        return false;
    }

    const QJsonObject root = doc.object();
    const QJsonObject modelObj = root.value(QStringLiteral("model")).toObject();
    const QJsonValue vocabVal = modelObj.value(QStringLiteral("vocab"));

    bool sawByteLevelMarker = false;
    bool sawSentencePieceMarker = false;

    if (vocabVal.isObject()) {
        const QJsonObject vocabObj = vocabVal.toObject();
        m_idToToken.reserve(vocabObj.size());
        for (auto it = vocabObj.constBegin(); it != vocabObj.constEnd(); ++it) {
            const int64_t id = static_cast<int64_t>(it.value().toInteger(-1));
            if (id < 0)
                continue;
            const QString tok = it.key();
            m_idToToken.insert(id, tok);
            if (tok.contains(QChar(0x0120))) // 'Ġ'
                sawByteLevelMarker = true;
            if (tok.contains(QChar(0x2581))) // '▁'
                sawSentencePieceMarker = true;
        }
    } else if (vocabVal.isArray()) {
        // Formato SentencePiece Unigram: array de [token, score]
        const QJsonArray arr = vocabVal.toArray();
        m_idToToken.reserve(arr.size());
        for (int64_t id = 0; id < arr.size(); ++id) {
            const QJsonArray pair = arr[qsizetype(id)].toArray();
            if (pair.isEmpty())
                continue;
            const QString tok = pair[0].toString();
            m_idToToken.insert(id, tok);
            if (tok.contains(QChar(0x2581)))
                sawSentencePieceMarker = true;
        }
    }

    const QJsonArray addedTokens = root.value(QStringLiteral("added_tokens")).toArray();
    for (const QJsonValue& val : addedTokens) {
        const QJsonObject obj = val.toObject();
        const int64_t id = static_cast<int64_t>(obj.value(QStringLiteral("id")).toInteger(-1));
        const QString content = obj.value(QStringLiteral("content")).toString();
        if (id < 0 || content.isEmpty())
            continue;
        m_idToToken.insert(id, content);
        if (obj.value(QStringLiteral("special")).toBool(false))
            m_specialIds.insert(id);

        if (content == QLatin1String("<pad>")) {
            m_padId = id;
            m_specialIds.insert(id);
        } else if (content == QLatin1String("<s>") || content == QLatin1String("<bos>")) {
            m_bosId = id;
            m_specialIds.insert(id);
        } else if (content == QLatin1String("</s>") || content == QLatin1String("<eos>")) {
            m_eosId = id;
            m_specialIds.insert(id);
        } else if (content == QLatin1String("<unk>")) {
            m_unkId = id;
            m_specialIds.insert(id);
        } else if (content == QLatin1String("<mask>")) {
            m_specialIds.insert(id);
        }
    }

    // Garantizar defaults para los tokens especiales estándar si no estaban en added_tokens
    for (const int64_t id : {m_padId, m_bosId, m_eosId, m_unkId}) {
        const QString tok = m_idToToken.value(id);
        if (tok.startsWith(u'<') && tok.endsWith(u'>'))
            m_specialIds.insert(id);
    }

    const QString decoderType = root.value(QStringLiteral("decoder")).toObject().value(QStringLiteral("type")).toString();
    if (decoderType.compare(QLatin1String("ByteLevel"), Qt::CaseInsensitive) == 0) {
        m_isByteLevel = true;
    } else if (decoderType.compare(QLatin1String("Metaspace"), Qt::CaseInsensitive) == 0
               || decoderType.compare(QLatin1String("SentencePiece"), Qt::CaseInsensitive) == 0) {
        m_isByteLevel = false;
    } else {
        m_isByteLevel = !sawSentencePieceMarker || sawByteLevelMarker;
    }

    if (m_idToToken.isEmpty()) {
        if (errorOut)
            *errorOut = QStringLiteral("El vocabulario de tokenizer.json está vacío.");
        return false;
    }
    return true;
}

QString MathOcrTokenizer::decode(const QVector<int64_t>& tokenIds, bool skipSpecialTokens) const {
    if (m_idToToken.isEmpty() || tokenIds.isEmpty())
        return {};

    if (m_isByteLevel) {
        const auto& u2b = byteLevelUnicodeToByteTable();
        QByteArray rawBytes;
        rawBytes.reserve(tokenIds.size() * 4);
        for (const int64_t id : tokenIds) {
            if (skipSpecialTokens && m_specialIds.contains(id))
                continue;
            const QString tok = m_idToToken.value(id);
            if (tok.isEmpty())
                continue;
            const QList<uint> codepoints = tok.toUcs4();
            for (const uint cp : codepoints) {
                if (cp < u2b.size() && u2b[cp] >= 0) {
                    rawBytes.append(static_cast<char>(static_cast<uint8_t>(u2b[cp])));
                } else {
                    const char32_t c32 = static_cast<char32_t>(cp);
                    rawBytes.append(QString::fromUcs4(&c32, 1).toUtf8());
                }
            }
        }
        return QString::fromUtf8(rawBytes).trimmed();
    }

    QString out;
    for (const int64_t id : tokenIds) {
        if (skipSpecialTokens && m_specialIds.contains(id))
            continue;
        QString tok = m_idToToken.value(id);
        if (tok.isEmpty())
            continue;
        tok.replace(QChar(0x2581), u' ');
        out.append(tok);
    }
    return out.trimmed();
}

// --- MathOcrEngine::Impl ---

struct MathOcrEngine::Impl {
    mutable QMutex mutex;
    OrtHandle<OrtSession> encoderSession;
    OrtHandle<OrtSession> decoderSession;

    QByteArray encoderInputName = QByteArrayLiteral("pixel_values");
    QByteArray encoderOutputName = QByteArrayLiteral("last_hidden_state");
    QByteArray decoderInputIdsName = QByteArrayLiteral("input_ids");
    QByteArray decoderEncHiddenName = QByteArrayLiteral("encoder_hidden_states");
    QByteArray decoderLogitsName = QByteArrayLiteral("logits");

    CachedFormulaDecoder cachedDecoder; // activo solo con TexTeller
    std::atomic<bool> readsWholeLines{false};
    MathOcrTokenizer tokenizer;
    QString loadedModelDir;
    std::atomic<bool> modelsLoadedAtomic{false};
    bool modelsLoaded = false;

    int inputWidth = kDefaultImageSize;
    int inputHeight = kDefaultImageSize;
    int inputChannels = 3;
    float rescaleFactor = 1.0f / 255.0f;
    std::array<float, 3> imageMean = {0.5f, 0.5f, 0.5f};
    std::array<float, 3> imageStd = {0.5f, 0.5f, 0.5f};
    std::array<float, 256> lutR{};
    std::array<float, 256> lutG{};
    std::array<float, 256> lutB{};
    std::vector<float> inputDataBuf;
    std::vector<float> encHiddenBatchBuf;
    std::vector<int64_t> idsFlatBuf;
    std::vector<float> stepLogitsBuf;
    int64_t decoderStartTokenId = 1;
    int64_t eosTokenId = 2;
    int64_t padTokenId = 0;
    int maxNewTokens = kMaxGeneratedTokens;

    ~Impl() {
        resetSessions();
    }

    void resetSessions() {
        decoderSession.reset();
        encoderSession.reset();
        cachedDecoder.clear();
        tokenizer.clear();
        // Las sesiones no son dueñas de los tensores de trabajo reutilizables.
        std::vector<float>().swap(inputDataBuf);
        std::vector<float>().swap(encHiddenBatchBuf);
        std::vector<int64_t>().swap(idsFlatBuf);
        std::vector<float>().swap(stepLogitsBuf);
        loadedModelDir.clear();
        modelsLoaded = false;
        modelsLoadedAtomic.store(false, std::memory_order_release);
    }

    bool inspectSessionNames(const OrtApi* api,
                             OrtSession* session,
                             QVector<QByteArray>& inputNames,
                             QVector<QByteArray>& outputNames,
                             QString* errorOut) {
        OrtAllocator* allocator = nullptr;
        if (!ortCheck(api, api->GetAllocatorWithDefaultOptions(&allocator), errorOut) || !allocator)
            return false;

        size_t inCount = 0;
        if (!ortCheck(api, api->SessionGetInputCount(session, &inCount), errorOut))
            return false;
        inputNames.clear();
        inputNames.reserve(qsizetype(inCount));
        for (size_t i = 0; i < inCount; ++i) {
            OrtAllocString s{api, allocator, nullptr};
            if (!ortCheck(api, api->SessionGetInputName(session, i, allocator, &s.ptr), errorOut))
                return false;
            inputNames.append(QByteArray(s.ptr));
        }

        size_t outCount = 0;
        if (!ortCheck(api, api->SessionGetOutputCount(session, &outCount), errorOut))
            return false;
        outputNames.clear();
        outputNames.reserve(qsizetype(outCount));
        for (size_t i = 0; i < outCount; ++i) {
            OrtAllocString s{api, allocator, nullptr};
            if (!ortCheck(api, api->SessionGetOutputName(session, i, allocator, &s.ptr), errorOut))
                return false;
            outputNames.append(QByteArray(s.ptr));
        }
        return true;
    }

    bool loadModelLocked(const QString& requestedDir, QString* errorOut) {
        const QString dirPath = requestedDir.isEmpty() ? MathOcrEngine::defaultModelDir() : requestedDir;
        const QString canonical = QFileInfo(dirPath).absoluteFilePath();
        if (modelsLoaded && loadedModelDir == canonical)
            return true;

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

        const QDir dir(canonical);
        const QString encoderPath = dir.filePath(QStringLiteral("encoder_model.onnx"));
        const QString decoderPath = dir.filePath(QStringLiteral("decoder_model.onnx"));
        const QString tokenizerPath = dir.filePath(QStringLiteral("tokenizer.json"));
        const QString configPath = dir.filePath(QStringLiteral("config.json"));
        const QString preprocPath = dir.filePath(QStringLiteral("preprocessor_config.json"));
        const QString genConfigPath = dir.filePath(QStringLiteral("generation_config.json"));

        for (const QString& req : {encoderPath, decoderPath, tokenizerPath, configPath}) {
            if (!fileNonEmpty(req)) {
                if (errorOut)
                    *errorOut = QStringLiteral("Falta el archivo requerido del modelo: %1").arg(req);
                return false;
            }
        }

        resetSessions();

        // Valores por defecto de pix2text-mfr-1.5
        inputWidth = kDefaultImageSize;
        inputHeight = kDefaultImageSize;
        inputChannels = 3;
        rescaleFactor = 1.0f / 255.0f;
        imageMean = {0.5f, 0.5f, 0.5f};
        imageStd = {0.5f, 0.5f, 0.5f};
        decoderStartTokenId = 1;
        eosTokenId = 2;
        padTokenId = 0;
        maxNewTokens = kMaxGeneratedTokens;

        if (!tokenizer.loadFromFile(tokenizerPath, errorOut)) {
            resetSessions();
            return false;
        }
        decoderStartTokenId = tokenizer.bosTokenId();
        eosTokenId = tokenizer.eosTokenId();
        padTokenId = tokenizer.padTokenId();

        int64_t decoderHeads = 0;
        int64_t decoderHeadSize = 0;
        QJsonObject cfgObj;
        if (readJsonFile(configPath, cfgObj)) {
            if (cfgObj.contains(QStringLiteral("decoder_start_token_id")))
                decoderStartTokenId = cfgObj.value(QStringLiteral("decoder_start_token_id")).toInteger(decoderStartTokenId);
            if (cfgObj.contains(QStringLiteral("eos_token_id")))
                eosTokenId = cfgObj.value(QStringLiteral("eos_token_id")).toInteger(eosTokenId);
            if (cfgObj.contains(QStringLiteral("pad_token_id")))
                padTokenId = cfgObj.value(QStringLiteral("pad_token_id")).toInteger(padTokenId);
            const QJsonObject decoderCfg = cfgObj.value(QStringLiteral("decoder")).toObject();
            decoderHeads = decoderCfg.value(QStringLiteral("decoder_attention_heads")).toInteger(0);
            if (decoderHeads > 0)
                decoderHeadSize = decoderCfg.value(QStringLiteral("d_model")).toInteger(0) / decoderHeads;
            const int encSize = cfgObj.value(QStringLiteral("encoder")).toObject().value(QStringLiteral("image_size")).toInt(0);
            if (encSize >= 32 && encSize <= 2048) {
                inputWidth = encSize;
                inputHeight = encSize;
            }
        }

        QJsonObject prepObj;
        if (QFileInfo::exists(preprocPath) && readJsonFile(preprocPath, prepObj)) {
            const QJsonObject sizeObj = prepObj.value(QStringLiteral("size")).toObject();
            const int w = sizeObj.value(QStringLiteral("width")).toInt(0);
            const int h = sizeObj.value(QStringLiteral("height")).toInt(0);
            if (w >= 32 && w <= 2048 && h >= 32 && h <= 2048) {
                inputWidth = w;
                inputHeight = h;
            }
            inputChannels = prepObj.value(QStringLiteral("num_channels")).toInt(3) == 1 ? 1 : 3;
            const bool doRescale = prepObj.value(QStringLiteral("do_rescale")).toBool(true);
            rescaleFactor = doRescale
                                ? float(prepObj.value(QStringLiteral("rescale_factor")).toDouble(1.0 / 255.0))
                                : 1.0f;
            const bool doNorm = prepObj.value(QStringLiteral("do_normalize")).toBool(true);
            if (doNorm) {
                const QJsonArray meanArr = prepObj.value(QStringLiteral("image_mean")).toArray();
                const QJsonArray stdArr = prepObj.value(QStringLiteral("image_std")).toArray();
                if (meanArr.size() == inputChannels) {
                    for (int i = 0; i < inputChannels; ++i)
                        imageMean[size_t(i)] = float(meanArr[i].toDouble(0.5));
                }
                if (stdArr.size() == inputChannels) {
                    for (int i = 0; i < inputChannels; ++i) {
                        const float v = float(stdArr[i].toDouble(0.5));
                        imageStd[size_t(i)] = (std::abs(v) > 1e-6f) ? v : 1.0f;
                    }
                }
            } else {
                imageMean = {0.0f, 0.0f, 0.0f};
                imageStd = {1.0f, 1.0f, 1.0f};
            }
        }

        QJsonObject genObj;
        if (QFileInfo::exists(genConfigPath) && readJsonFile(genConfigPath, genObj)) {
            if (genObj.contains(QStringLiteral("decoder_start_token_id")))
                decoderStartTokenId = genObj.value(QStringLiteral("decoder_start_token_id")).toInteger(decoderStartTokenId);
            else if (genObj.contains(QStringLiteral("bos_token_id")))
                decoderStartTokenId = genObj.value(QStringLiteral("bos_token_id")).toInteger(decoderStartTokenId);
            if (genObj.contains(QStringLiteral("eos_token_id")))
                eosTokenId = genObj.value(QStringLiteral("eos_token_id")).toInteger(eosTokenId);
            if (genObj.contains(QStringLiteral("pad_token_id")))
                padTokenId = genObj.value(QStringLiteral("pad_token_id")).toInteger(padTokenId);
            const int cfgMax = genObj.value(QStringLiteral("max_new_tokens")).toInt(kMaxGeneratedTokens);
            maxNewTokens = std::clamp(cfgMax, 16, kMaxGeneratedTokens);
        }

        // Opciones de sesión con hilos acotados y optimización completa
        OrtSessionOptions* rawOpts = nullptr;
        if (!ortCheck(api, api->CreateSessionOptions(&rawOpts), errorOut) || !rawOpts) {
            resetSessions();
            return false;
        }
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
            resetSessions();
            return false;
        }

#ifdef _WIN32
        const std::wstring encNative = encoderPath.toStdWString();
        const std::wstring decNative = decoderPath.toStdWString();
        const ORTCHAR_T* encPtr = encNative.c_str();
        const ORTCHAR_T* decPtr = decNative.c_str();
#else
        const QByteArray encNative = QFile::encodeName(encoderPath);
        const QByteArray decNative = QFile::encodeName(decoderPath);
        const ORTCHAR_T* encPtr = encNative.constData();
        const ORTCHAR_T* decPtr = decNative.constData();
#endif

        OrtSession* rawEnc = nullptr;
        if (!ortCheck(api, api->CreateSession(env, encPtr, opts.get(), &rawEnc), errorOut) || !rawEnc) {
            resetSessions();
            return false;
        }
        encoderSession = OrtHandle<OrtSession>(api->ReleaseSession, rawEnc);

        OrtSession* rawDec = nullptr;
        if (!ortCheck(api, api->CreateSession(env, decPtr, opts.get(), &rawDec), errorOut) || !rawDec) {
            resetSessions();
            return false;
        }
        decoderSession = OrtHandle<OrtSession>(api->ReleaseSession, rawDec);

        QVector<QByteArray> encIns, encOuts, decIns, decOuts;
        if (!inspectSessionNames(api, encoderSession.get(), encIns, encOuts, errorOut)
            || !inspectSessionNames(api, decoderSession.get(), decIns, decOuts, errorOut)) {
            resetSessions();
            return false;
        }

        if (encIns.isEmpty() || encOuts.isEmpty() || decIns.size() < 2 || decOuts.isEmpty()) {
            if (errorOut)
                *errorOut = QStringLiteral("Las entradas/salidas ONNX no coinciden con encoder-decoder.");
            resetSessions();
            return false;
        }

        encoderInputName = encIns.contains(QByteArrayLiteral("pixel_values"))
                               ? QByteArrayLiteral("pixel_values")
                               : encIns[0];
        encoderOutputName = encOuts.contains(QByteArrayLiteral("last_hidden_state"))
                                ? QByteArrayLiteral("last_hidden_state")
                                : encOuts[0];
        decoderInputIdsName = decIns.contains(QByteArrayLiteral("input_ids"))
                                  ? QByteArrayLiteral("input_ids")
                                  : decIns[0];
        decoderEncHiddenName = decIns.contains(QByteArrayLiteral("encoder_hidden_states"))
                                   ? QByteArrayLiteral("encoder_hidden_states")
                                   : decIns[1];
        decoderLogitsName = decOuts.contains(QByteArrayLiteral("logits"))
                                ? QByteArrayLiteral("logits")
                                : decOuts[0];

        readsWholeLines = cachedDecoder.configure(decIns, decOuts, decoderHeads, decoderHeadSize);

        const float invStdR = 1.0f / imageStd[0];
        const float invStdG = 1.0f / imageStd[1];
        const float invStdB = 1.0f / imageStd[2];
        for (int v = 0; v < 256; ++v) {
            const float f = float(v) * rescaleFactor;
            lutR[size_t(v)] = (f - imageMean[0]) * invStdR;
            lutG[size_t(v)] = (f - imageMean[1]) * invStdG;
            lutB[size_t(v)] = (f - imageMean[2]) * invStdB;
        }
        loadedModelDir = canonical;
        modelsLoaded = true;
        modelsLoadedAtomic.store(true, std::memory_order_release);
        return true;
    }
};

// --- MathOcrEngine ---

MathOcrEngine& MathOcrEngine::instance() {
    static MathOcrEngine engine;
    return engine;
}

MathOcrEngine::MathOcrEngine() {
    // Garantiza que OnnxRuntimeLoader se construya antes y se destruya después que este singleton.
    (void)OnnxRuntimeLoader::instance();
    m_impl = std::make_unique<Impl>();
}

MathOcrEngine::~MathOcrEngine() = default;

QString MathOcrEngine::defaultModelDir() {
    const QString envOverride = qEnvironmentVariable("FINILY_MATH_MODEL_DIR").trimmed();
    if (!envOverride.isEmpty())
        return envOverride;
#ifdef Q_OS_ANDROID
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
           + QStringLiteral("/models/pix2text-mfr-1.5");
#else
    QString genericData = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (genericData.isEmpty())
        genericData = QDir::homePath() + QStringLiteral("/.local/share");
    return genericData + QStringLiteral("/Finily/models/texteller-3-int8");
#endif
}

bool MathOcrEngine::isRuntimeAvailable(QString* errorOut) const {
    return OnnxRuntimeLoader::instance().isAvailable(errorOut);
}

bool MathOcrEngine::isModelReady(const QString& modelDir) const {
    const QString dirPath = modelDir.isEmpty() ? defaultModelDir() : modelDir;
    const QDir dir(dirPath);
    if (!dir.exists())
        return false;
    return fileNonEmpty(dir.filePath(QStringLiteral("encoder_model.onnx")))
           && fileNonEmpty(dir.filePath(QStringLiteral("decoder_model.onnx")))
           && fileNonEmpty(dir.filePath(QStringLiteral("tokenizer.json")))
           && fileNonEmpty(dir.filePath(QStringLiteral("config.json")));
}

bool MathOcrEngine::isModelLoaded() const {
    return m_impl->modelsLoadedAtomic.load(std::memory_order_acquire);
}

bool MathOcrEngine::isLineMode() const {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->readsWholeLines;
}

bool MathOcrEngine::loadModel(const QString& modelDir, QString* errorOut) {
    QMutexLocker locker(&m_impl->mutex);
    return m_impl->loadModelLocked(modelDir, errorOut);
}

void MathOcrEngine::unloadModel() {
    QMutexLocker locker(&m_impl->mutex);
    m_impl->resetSessions();
}

namespace {

QImage rasterizeStrokesImpl(const QVector<Stroke>& strokes,
                            const QSet<QString>& selectedIds,
                            double strokeToGlyphRatio,
                            bool tightCrop) {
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
    if (tightCrop) {
        const double padPx = std::max(14.0, charSymbolWorld * scale * 0.35);
        rw = std::clamp(int(std::lround(w * scale + 2.0 * padPx)), 64, kDefaultImageSize);
        rh = std::clamp(int(std::lround(h * scale + 2.0 * padPx)), 64, kDefaultImageSize);
    } else if (contentAspect > 5.5) {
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

QImage MathOcrEngine::imageForModel(const QVector<Stroke>& strokes, const QSet<QString>& ids) {
    loadModel(); // el encuadre depende del modelo; si ya está cargado no hace nada
    return m_impl->readsWholeLines ? rasterizeStrokesForLines(strokes, ids) : rasterizeStrokesForOcr(strokes, ids);
}

QImage MathOcrEngine::rasterizeStrokesForOcr(const QVector<Stroke>& strokes,
                                             const QSet<QString>& selectedIds) {
    return rasterizeStrokesImpl(strokes, selectedIds, 0.048, false);
}

QImage MathOcrEngine::rasterizeStrokesForOcrTight(const QVector<Stroke>& strokes,
                                                  const QSet<QString>& selectedIds) {
    return rasterizeStrokesImpl(strokes, selectedIds, 0.065, true);
}

QImage MathOcrEngine::rasterizeStrokesForOcrBold(const QVector<Stroke>& strokes,
                                                 const QSet<QString>& selectedIds) {
    return rasterizeStrokesImpl(strokes, selectedIds, 0.068, false);
}

MathOcrResult MathOcrEngine::recognizeImage(const QImage& image) {
    return recognizeImageInternal(image, false);
}

MathOcrResult MathOcrEngine::recognizeImageFast(const QImage& image) {
    return recognizeImageInternal(image, true);
}

MathOcrResult MathOcrEngine::recognizeImageInternal(const QImage& image, bool fastMode) {
    if (image.isNull() || image.width() <= 0 || image.height() <= 0)
        return {false, {}, QStringLiteral("Imagen vacía o inválida para OCR."), 0, {}};

    QElapsedTimer timer;
    timer.start();

    QMutexLocker locker(&m_impl->mutex);
    QString err;
    if (!m_impl->modelsLoaded && !m_impl->loadModelLocked({}, &err))
        return {false, {}, err, int(timer.elapsed()), {}};

    const int targetW = m_impl->inputWidth;
    const int targetH = m_impl->inputHeight;

    // Aplanar transparencia sobre blanco puro antes de normalizar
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

    rgb = prepareImageForEncoder(rgb, targetW, targetH);

    // Convertir RGB888 HWC -> tensor NCHW float32 [1, 3, H, W] reutilizando el buffer y LUTs.
    const size_t planeSize = size_t(targetW) * size_t(targetH);
    const size_t inputElems = size_t(m_impl->inputChannels) * planeSize;
    if (m_impl->inputDataBuf.size() != inputElems)
        m_impl->inputDataBuf.resize(inputElems);
    float* chR = m_impl->inputDataBuf.data();
    float* chG = m_impl->inputChannels == 3 ? chR + planeSize : nullptr;
    float* chB = m_impl->inputChannels == 3 ? chR + 2 * planeSize : nullptr;
    const auto& lutR = m_impl->lutR;
    const auto& lutG = m_impl->lutG;
    const auto& lutB = m_impl->lutB;

    for (int y = 0; y < targetH; ++y) {
        const uint8_t* row = rgb.constScanLine(y);
        const size_t rowOffset = size_t(y) * size_t(targetW);
        for (int x = 0; x < targetW; ++x) {
            const size_t idx = rowOffset + size_t(x);
            if (m_impl->inputChannels == 1) {
                const uint8_t lum = uint8_t((77u * row[3 * x + 0] + 150u * row[3 * x + 1] + 29u * row[3 * x + 2]) >> 8);
                chR[idx] = lutR[lum];
                continue;
            }
            chR[idx] = lutR[row[3 * x + 0]];
            chG[idx] = lutG[row[3 * x + 1]];
            chB[idx] = lutB[row[3 * x + 2]];
        }
    }

    auto& loader = OnnxRuntimeLoader::instance();
    const OrtApi* api = loader.api();
    OrtMemoryInfo* memInfo = loader.cpuMemoryInfo();
    if (!api || !memInfo)
        return {false, {}, QStringLiteral("ONNX Runtime no disponible."), int(timer.elapsed()), {}};

    const std::array<int64_t, 4> encShape = {1, int64_t(m_impl->inputChannels), int64_t(targetH), int64_t(targetW)};
    OrtValue* rawPixelTensor = nullptr;
    if (!ortCheck(api,
                  api->CreateTensorWithDataAsOrtValue(memInfo,
                                                       m_impl->inputDataBuf.data(),
                                                       m_impl->inputDataBuf.size() * sizeof(float),
                                                       encShape.data(),
                                                       encShape.size(),
                                                       ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
                                                       &rawPixelTensor),
                  &err)
        || !rawPixelTensor) {
        return {false, {}, err, int(timer.elapsed()), {}};
    }
    OrtHandle<OrtValue> pixelTensor(api->ReleaseValue, rawPixelTensor);

    const char* encInputNames[] = {m_impl->encoderInputName.constData()};
    const char* encOutputNames[] = {m_impl->encoderOutputName.constData()};
    const OrtValue* encInputs[] = {pixelTensor.get()};
    OrtValue* rawEncHidden = nullptr;

    if (!ortCheck(api,
                  api->Run(m_impl->encoderSession.get(),
                           nullptr,
                           encInputNames,
                           encInputs,
                           1,
                           encOutputNames,
                           1,
                           &rawEncHidden),
                  &err)
        || !rawEncHidden) {
        return {false, {}, err, int(timer.elapsed()), {}};
    }
    OrtHandle<OrtValue> encoderHidden(api->ReleaseValue, rawEncHidden);

    if (m_impl->cachedDecoder.isActive()) {
        CachedFormulaDecoder::Request request;
        request.api = api;
        request.memory = memInfo;
        request.session = m_impl->decoderSession.get();
        request.encoded = encoderHidden.get();
        request.startToken = m_impl->decoderStartTokenId;
        request.endToken = m_impl->eosTokenId;
        request.padToken = m_impl->padTokenId;
        request.maxValidToken = m_impl->readsWholeLines ? 11500 : -1;
        request.maxTokens = fastMode
            ? std::min(m_impl->maxNewTokens, kFastMaxGeneratedTokens)
            : m_impl->maxNewTokens;
        request.alternatives = fastMode ? 0 : kModelAlternatives;
        QVector<QVector<int64_t>> readings;
        if (!m_impl->cachedDecoder.read(request, readings, &err))
            return {false, {}, err, int(timer.elapsed()), {}};
        QStringList valid;
        QString invalid;
        for (const QVector<int64_t>& tokens : std::as_const(readings)) {
            const QString latex = cleanRecognizedLatex(m_impl->tokenizer.decode(tokens, true));
            if (latex.isEmpty())
                continue;
            if (validateLatexFormula(latex))
                valid.append(latex);
            else if (invalid.isEmpty())
                invalid = latex;
        }
        if (valid.isEmpty() && !invalid.isEmpty())
            valid.append(invalid);
        if (valid.isEmpty())
            return {false, {}, QStringLiteral("No se pudo extraer ninguna fórmula válida."), int(timer.elapsed()), {}};
        const QString initialBest = valid.front();
        QStringList candidates = {initialBest};
        if (!fastMode) {
            for (const QString& other : buildConfusableAlternatives(initialBest, valid)) {
                if (!candidates.contains(other) && candidates.size() < kMaxCandidates && validateLatexFormula(other))
                    candidates.append(other);
            }
            for (qsizetype i = 1; i < candidates.size(); ++i) {
                if (userPreferenceScoreForTransition(candidates[0], candidates[i]) >= 2
                    && validateLatexFormula(candidates[i])) {
                    candidates.swapItemsAt(0, i);
                    break;
                }
            }
        }
        const QString best = candidates.front();
        return {true, best, {}, int(timer.elapsed()), candidates};
    }

    // Inspeccionar forma y buffer de encoder_hidden_states para replicarlo en batch durante Beam Search
    OrtTensorTypeAndShapeInfo* rawEncInfo = nullptr;
    if (!ortCheck(api, api->GetTensorTypeAndShape(encoderHidden.get(), &rawEncInfo), &err)
        || !rawEncInfo) {
        return {false, {}, err, int(timer.elapsed()), {}};
    }
    OrtHandle<OrtTensorTypeAndShapeInfo> encInfo(api->ReleaseTensorTypeAndShapeInfo, rawEncInfo);

    size_t encDimCount = 0;
    if (!ortCheck(api, api->GetDimensionsCount(encInfo.get(), &encDimCount), &err) || encDimCount < 2) {
        return {false, {}, QStringLiteral("Forma inválida de salida del encoder."), int(timer.elapsed()), {}};
    }
    std::vector<int64_t> encDims(encDimCount, 0);
    if (!ortCheck(api, api->GetDimensions(encInfo.get(), encDims.data(), encDimCount), &err))
        return {false, {}, err, int(timer.elapsed()), {}};

    size_t encSingleElems = 1;
    for (size_t d = 1; d < encDimCount; ++d) {
        if (encDims[d] <= 0)
            return {false, {}, QStringLiteral("Dimensiones vacías en encoder_hidden_states."), int(timer.elapsed()), {}};
        encSingleElems *= size_t(encDims[d]);
    }

    void* rawEncData = nullptr;
    if (!ortCheck(api, api->GetTensorMutableData(encoderHidden.get(), &rawEncData), &err) || !rawEncData)
        return {false, {}, err, int(timer.elapsed()), {}};
    const float* encHiddenSinglePtr = static_cast<const float*>(rawEncData);

    const int maxBeams = fastMode ? 1 : kBeamWidth;
    const int stepLimit = fastMode
        ? std::min(m_impl->maxNewTokens, kFastMaxGeneratedTokens)
        : m_impl->maxNewTokens;

    // Pre-replicar encoder_hidden_states solo si el modo usa > 1 beam (buffer persistente)
    std::vector<float>& encHiddenBatchBuf = m_impl->encHiddenBatchBuf;
    if (maxBeams > 1) {
        const size_t need = size_t(maxBeams) * encSingleElems;
        if (encHiddenBatchBuf.size() < need)
            encHiddenBatchBuf.resize(need);
        for (int b = 0; b < maxBeams; ++b) {
            std::copy_n(encHiddenSinglePtr, encSingleElems, encHiddenBatchBuf.data() + size_t(b) * encSingleElems);
        }
    }

    const char* decInputNames[] = {
        m_impl->decoderInputIdsName.constData(),
        m_impl->decoderEncHiddenName.constData(),
    };
    const char* decOutputNames[] = {m_impl->decoderLogitsName.constData()};

    bool decoderSupportsBatch = true;

    // Ejecuta un paso del decoder para `batchSize` secuencias de igual longitud `seqLen`
    // y llena `outLastLogits` con [batchSize * vocabSize] floats (último paso de cada beam).
    auto runDecoderStep = [&](const QVector<QVector<int64_t>>& seqs,
                              std::vector<float>& outLastLogits,
                              int64_t& outVocabSize,
                              QString* stepErr) -> bool {
        const int batchSize = int(seqs.size());
        const int64_t seqLen = int64_t(seqs[0].size());

        auto runSingle = [&](const QVector<int64_t>& seq,
                             std::vector<float>& dstBuf,
                             size_t dstOffset,
                             int64_t& vocabOut,
                             QString* singleErr) -> bool {
            const std::array<int64_t, 2> idsShape = {1, int64_t(seq.size())};
            OrtValue* rawIdsTensor = nullptr;
            if (!ortCheck(api,
                          api->CreateTensorWithDataAsOrtValue(memInfo,
                                                               const_cast<int64_t*>(seq.data()),
                                                               size_t(seq.size()) * sizeof(int64_t),
                                                               idsShape.data(),
                                                               idsShape.size(),
                                                               ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64,
                                                               &rawIdsTensor),
                          singleErr)
                || !rawIdsTensor) {
                return false;
            }
            OrtHandle<OrtValue> idsTensor(api->ReleaseValue, rawIdsTensor);

            const OrtValue* decInputs[] = {idsTensor.get(), encoderHidden.get()};
            OrtValue* rawLogits = nullptr;
            if (!ortCheck(api,
                          api->Run(m_impl->decoderSession.get(),
                                   nullptr,
                                   decInputNames,
                                   decInputs,
                                   2,
                                   decOutputNames,
                                   1,
                                   &rawLogits),
                          singleErr)
                || !rawLogits) {
                return false;
            }
            OrtHandle<OrtValue> logitsTensor(api->ReleaseValue, rawLogits);

            OrtTensorTypeAndShapeInfo* rawShapeInfo = nullptr;
            if (!ortCheck(api, api->GetTensorTypeAndShape(logitsTensor.get(), &rawShapeInfo), singleErr)
                || !rawShapeInfo) {
                return false;
            }
            OrtHandle<OrtTensorTypeAndShapeInfo> shapeInfo(api->ReleaseTensorTypeAndShapeInfo, rawShapeInfo);

            size_t dimCount = 0;
            if (!ortCheck(api, api->GetDimensionsCount(shapeInfo.get(), &dimCount), singleErr) || dimCount < 2) {
                if (singleErr)
                    *singleErr = QStringLiteral("Forma de logits inválida del decoder.");
                return false;
            }
            std::vector<int64_t> dims(dimCount, 0);
            if (!ortCheck(api, api->GetDimensions(shapeInfo.get(), dims.data(), dimCount), singleErr))
                return false;

            const int64_t outSeqLen = dims[dimCount - 2];
            const int64_t vocabSize = dims[dimCount - 1];
            if (outSeqLen <= 0 || vocabSize <= 0) {
                if (singleErr)
                    *singleErr = QStringLiteral("Dimensiones vacías en logits del decoder.");
                return false;
            }

            void* rawData = nullptr;
            if (!ortCheck(api, api->GetTensorMutableData(logitsTensor.get(), &rawData), singleErr) || !rawData)
                return false;

            vocabOut = vocabSize;
            if (dstBuf.size() < dstOffset + size_t(vocabSize))
                dstBuf.resize(dstOffset + size_t(vocabSize));
            const float* logitsPtr = static_cast<const float*>(rawData);
            const float* lastStepPtr = logitsPtr + size_t(outSeqLen - 1) * size_t(vocabSize);
            std::copy_n(lastStepPtr, size_t(vocabSize), dstBuf.data() + dstOffset);
            return true;
        };

        if (batchSize == 1 || !decoderSupportsBatch) {
            outLastLogits.clear();
            outVocabSize = 0;
            for (int b = 0; b < batchSize; ++b) {
                int64_t v = 0;
                const size_t offset = (outVocabSize > 0) ? (size_t(b) * size_t(outVocabSize)) : 0;
                if (!runSingle(seqs[b], outLastLogits, offset, v, stepErr))
                    return false;
                if (b == 0) {
                    outVocabSize = v;
                    outLastLogits.resize(size_t(batchSize) * size_t(outVocabSize));
                }
            }
            return true;
        }

        // Intento batched [batchSize, seqLen] con encoder_hidden_states [batchSize, ...]
        std::vector<int64_t>& idsFlat = m_impl->idsFlatBuf;
        const size_t idsNeed = size_t(batchSize) * size_t(seqLen);
        if (idsFlat.size() < idsNeed)
            idsFlat.resize(idsNeed);
        for (int b = 0; b < batchSize; ++b) {
            std::copy_n(seqs[b].data(), size_t(seqLen), idsFlat.data() + size_t(b) * size_t(seqLen));
        }
        const std::array<int64_t, 2> idsShape = {int64_t(batchSize), seqLen};
        OrtValue* rawIdsTensor = nullptr;
        if (!ortCheck(api,
                      api->CreateTensorWithDataAsOrtValue(memInfo,
                                                           idsFlat.data(),
                                                           idsNeed * sizeof(int64_t),
                                                           idsShape.data(),
                                                           idsShape.size(),
                                                           ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64,
                                                           &rawIdsTensor),
                      stepErr)
            || !rawIdsTensor) {
            return false;
        }
        OrtHandle<OrtValue> idsTensor(api->ReleaseValue, rawIdsTensor);

        std::vector<int64_t> encBatchShape = encDims;
        encBatchShape[0] = int64_t(batchSize);
        OrtValue* rawEncBatchTensor = nullptr;
        if (!ortCheck(api,
                      api->CreateTensorWithDataAsOrtValue(memInfo,
                                                           encHiddenBatchBuf.data(),
                                                           size_t(batchSize) * encSingleElems * sizeof(float),
                                                           encBatchShape.data(),
                                                           encBatchShape.size(),
                                                           ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
                                                           &rawEncBatchTensor),
                      stepErr)
            || !rawEncBatchTensor) {
            return false;
        }
        OrtHandle<OrtValue> encBatchTensor(api->ReleaseValue, rawEncBatchTensor);

        const OrtValue* decInputs[] = {idsTensor.get(), encBatchTensor.get()};
        OrtValue* rawLogits = nullptr;
        QString batchErr;
        if (!ortCheck(api,
                      api->Run(m_impl->decoderSession.get(),
                               nullptr,
                               decInputNames,
                               decInputs,
                               2,
                               decOutputNames,
                               1,
                               &rawLogits),
                      &batchErr)
            || !rawLogits) {
            // Fallback limpio si el ONNX del decoder no soporta batch > 1
            decoderSupportsBatch = false;
            outLastLogits.clear();
            outVocabSize = 0;
            for (int b = 0; b < batchSize; ++b) {
                int64_t v = 0;
                const size_t offset = (outVocabSize > 0) ? (size_t(b) * size_t(outVocabSize)) : 0;
                if (!runSingle(seqs[b], outLastLogits, offset, v, stepErr))
                    return false;
                if (b == 0) {
                    outVocabSize = v;
                    outLastLogits.resize(size_t(batchSize) * size_t(outVocabSize));
                }
            }
            return true;
        }
        OrtHandle<OrtValue> logitsTensor(api->ReleaseValue, rawLogits);

        OrtTensorTypeAndShapeInfo* rawShapeInfo = nullptr;
        if (!ortCheck(api, api->GetTensorTypeAndShape(logitsTensor.get(), &rawShapeInfo), stepErr)
            || !rawShapeInfo) {
            return false;
        }
        OrtHandle<OrtTensorTypeAndShapeInfo> shapeInfo(api->ReleaseTensorTypeAndShapeInfo, rawShapeInfo);

        size_t dimCount = 0;
        if (!ortCheck(api, api->GetDimensionsCount(shapeInfo.get(), &dimCount), stepErr) || dimCount < 3) {
            if (stepErr)
                *stepErr = QStringLiteral("Forma de logits batched inválida del decoder.");
            return false;
        }
        std::vector<int64_t> dims(dimCount, 0);
        if (!ortCheck(api, api->GetDimensions(shapeInfo.get(), dims.data(), dimCount), stepErr))
            return false;

        const int64_t outBatch = dims[0];
        const int64_t outSeqLen = dims[dimCount - 2];
        const int64_t vocabSize = dims[dimCount - 1];
        if (outBatch != batchSize || outSeqLen <= 0 || vocabSize <= 0) {
            if (stepErr)
                *stepErr = QStringLiteral("Dimensiones inconsistentes en logits batched del decoder.");
            return false;
        }

        void* rawData = nullptr;
        if (!ortCheck(api, api->GetTensorMutableData(logitsTensor.get(), &rawData), stepErr) || !rawData)
            return false;

        outVocabSize = vocabSize;
        outLastLogits.resize(size_t(batchSize) * size_t(vocabSize));
        const float* logitsPtr = static_cast<const float*>(rawData);
        const size_t batchStride = size_t(outSeqLen) * size_t(vocabSize);
        const size_t lastOffset = size_t(outSeqLen - 1) * size_t(vocabSize);
        for (int b = 0; b < batchSize; ++b) {
            const float* src = logitsPtr + size_t(b) * batchStride + lastOffset;
            std::copy_n(src, size_t(vocabSize), outLastLogits.data() + size_t(b) * size_t(vocabSize));
        }
        return true;
    };

    // Camino ultra-rápido greedy (SmartCalc y trozos grandes): argmax directo sobre el tensor de salida.
    if (fastMode) {
        QVector<int64_t> tokens;
        tokens.reserve(stepLimit + 1);
        tokens.append(m_impl->decoderStartTokenId);

        for (int step = 0; step < stepLimit; ++step) {
            const std::array<int64_t, 2> idsShape = {1, int64_t(tokens.size())};
            OrtValue* rawIdsTensor = nullptr;
            if (!ortCheck(api,
                          api->CreateTensorWithDataAsOrtValue(memInfo,
                                                               tokens.data(),
                                                               size_t(tokens.size()) * sizeof(int64_t),
                                                               idsShape.data(),
                                                               idsShape.size(),
                                                               ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64,
                                                               &rawIdsTensor),
                          &err)
                || !rawIdsTensor) {
                return {false, {}, err, int(timer.elapsed()), {}};
            }
            OrtHandle<OrtValue> idsTensor(api->ReleaseValue, rawIdsTensor);

            const OrtValue* decInputs[] = {idsTensor.get(), encoderHidden.get()};
            OrtValue* rawLogits = nullptr;
            if (!ortCheck(api,
                          api->Run(m_impl->decoderSession.get(),
                                   nullptr,
                                   decInputNames,
                                   decInputs,
                                   2,
                                   decOutputNames,
                                   1,
                                   &rawLogits),
                          &err)
                || !rawLogits) {
                return {false, {}, err, int(timer.elapsed()), {}};
            }
            OrtHandle<OrtValue> logitsTensor(api->ReleaseValue, rawLogits);

            OrtTensorTypeAndShapeInfo* rawShapeInfo = nullptr;
            if (!ortCheck(api, api->GetTensorTypeAndShape(logitsTensor.get(), &rawShapeInfo), &err)
                || !rawShapeInfo) {
                return {false, {}, err, int(timer.elapsed()), {}};
            }
            OrtHandle<OrtTensorTypeAndShapeInfo> shapeInfo(api->ReleaseTensorTypeAndShapeInfo, rawShapeInfo);

            size_t dimCount = 0;
            if (!ortCheck(api, api->GetDimensionsCount(shapeInfo.get(), &dimCount), &err) || dimCount < 2) {
                return {false, {}, QStringLiteral("Forma de logits inválida del decoder."), int(timer.elapsed()), {}};
            }
            std::vector<int64_t> dims(dimCount, 0);
            if (!ortCheck(api, api->GetDimensions(shapeInfo.get(), dims.data(), dimCount), &err))
                return {false, {}, err, int(timer.elapsed()), {}};

            const int64_t outSeqLen = dims[dimCount - 2];
            const int64_t vocabSize = dims[dimCount - 1];
            if (outSeqLen <= 0 || vocabSize <= 0)
                return {false, {}, QStringLiteral("Dimensiones vacías en logits del decoder."), int(timer.elapsed()), {}};

            void* rawData = nullptr;
            if (!ortCheck(api, api->GetTensorMutableData(logitsTensor.get(), &rawData), &err) || !rawData)
                return {false, {}, err, int(timer.elapsed()), {}};

            const float* logits = static_cast<const float*>(rawData)
                                + size_t(outSeqLen - 1) * size_t(vocabSize);
            int64_t bestId = m_impl->eosTokenId;
            float bestVal = -std::numeric_limits<float>::infinity();
            for (int64_t v = 0; v < vocabSize; ++v) {
                if (step == 0 && (v == m_impl->eosTokenId || v == m_impl->padTokenId))
                    continue;
                const float val = logits[v];
                if (std::isfinite(val) && val > bestVal) {
                    bestVal = val;
                    bestId = v;
                }
            }
            if (!std::isfinite(bestVal))
                break;
            tokens.append(bestId);
            if (bestId == m_impl->eosTokenId || bestId == m_impl->padTokenId)
                break;
        }

        const QString cleaned = cleanRecognizedLatex(m_impl->tokenizer.decode(tokens, true));
        if (cleaned.isEmpty())
            return {false, {}, QStringLiteral("No se pudo extraer ninguna fórmula válida."), int(timer.elapsed()), {}};
        return {true, cleaned, {}, int(timer.elapsed()), {cleaned}};
    }

    // Beam Search adaptativo (1..kBeamWidth): mantiene batch=1 en tokens claros y
    // solo ramifica a 2 beams cuando el margen top-1 vs top-2 es ambiguo.
    struct BeamState {
        QVector<int64_t> tokens;
        double logProbSum = 0.0;
    };
    auto normalizedScore = [](const BeamState& b) -> double {
        const int genLen = std::max(1, int(b.tokens.size()) - 1);
        return b.logProbSum / std::pow((5.0 + double(genLen)) / 6.0, kLengthPenaltyAlpha);
    };

    QVector<BeamState> activeBeams;
    activeBeams.append(BeamState{{m_impl->decoderStartTokenId}, 0.0});
    QVector<BeamState> finishedBeams;

    std::vector<float>& stepLogits = m_impl->stepLogitsBuf;
    int firstEosStep = -1;

    for (int step = 0; step < stepLimit; ++step) {
        if (activeBeams.isEmpty())
            break;
        if (firstEosStep >= 0 && step >= firstEosStep + kMaxExtraStepsAfterFirstEos)
            break;

        QVector<QVector<int64_t>> batchSeqs;
        batchSeqs.reserve(activeBeams.size());
        for (const BeamState& b : activeBeams)
            batchSeqs.append(b.tokens);

        int64_t vocabSize = 0;
        if (!runDecoderStep(batchSeqs, stepLogits, vocabSize, &err))
            return {false, {}, err, int(timer.elapsed()), {}};

        const int topKPerBeam = int(std::min<int64_t>(vocabSize, maxBeams * 2));
        QVector<BeamState> expanded;
        expanded.reserve(activeBeams.size() * topKPerBeam);
        bool stepIsAmbiguous = (activeBeams.size() > 1);

        for (int b = 0; b < activeBeams.size(); ++b) {
            const float* logits = stepLogits.data() + size_t(b) * size_t(vocabSize);

            float maxLogit = -std::numeric_limits<float>::infinity();
            for (int64_t v = 0; v < vocabSize; ++v) {
                const float val = logits[v];
                if (std::isfinite(val) && val > maxLogit)
                    maxLogit = val;
            }
            if (!std::isfinite(maxLogit))
                continue;

            const float cutoff = maxLogit - kLogitExpCutoff;
            double sumExp = 0.0;
            // Selección de top-K tokens y suma exponencial en un solo recorrido acotado
            struct TokScore {
                int64_t id = 0;
                float logit = -std::numeric_limits<float>::infinity();
            };
            QVector<TokScore> topToks;
            topToks.reserve(topKPerBeam + 1);
            for (int64_t v = 0; v < vocabSize; ++v) {
                const float val = logits[v];
                if (!std::isfinite(val))
                    continue;
                if (val >= cutoff)
                    sumExp += std::exp(double(val - maxLogit));
                if (topToks.size() < topKPerBeam || val > topToks.back().logit) {
                    auto it = topToks.begin();
                    while (it != topToks.end() && it->logit >= val)
                        ++it;
                    topToks.insert(it, TokScore{v, val});
                    if (topToks.size() > topKPerBeam)
                        topToks.removeLast();
                }
            }
            const double logZ = double(maxLogit) + std::log(std::max(sumExp, 1e-30));

            if (!stepIsAmbiguous && topToks.size() >= 2
                && (topToks[0].logit - topToks[1].logit) < kAdaptiveBeamSplitMargin) {
                stepIsAmbiguous = true;
            }

            const int emitCount = stepIsAmbiguous ? int(topToks.size()) : 1;
            int emitted = 0;
            for (const TokScore& ts : topToks) {
                if (step == 0 && (ts.id == m_impl->eosTokenId || ts.id == m_impl->padTokenId))
                    continue;
                BeamState next;
                next.tokens = activeBeams[b].tokens;
                next.tokens.append(ts.id);
                next.logProbSum = activeBeams[b].logProbSum + (double(ts.logit) - logZ);
                expanded.append(std::move(next));
                if (++emitted >= emitCount)
                    break;
            }
        }

        if (expanded.isEmpty())
            break;

        std::sort(expanded.begin(), expanded.end(),
                  [&](const BeamState& a, const BeamState& b) {
                      return normalizedScore(a) > normalizedScore(b);
                  });

        const int targetActiveCap = stepIsAmbiguous ? maxBeams : 1;
        QVector<BeamState> nextActive;
        nextActive.reserve(targetActiveCap);
        const int considerLimit = std::min(int(expanded.size()), maxBeams * 2);
        for (int i = 0; i < considerLimit; ++i) {
            const BeamState& cand = expanded[i];
            const int64_t lastTok = cand.tokens.back();
            if (lastTok == m_impl->eosTokenId || lastTok == m_impl->padTokenId) {
                if (i < maxBeams || finishedBeams.size() < maxBeams) {
                    finishedBeams.append(cand);
                    if (firstEosStep < 0)
                        firstEosStep = step;
                }
            } else if (nextActive.size() < targetActiveCap) {
                nextActive.append(cand);
            }
        }

        activeBeams = std::move(nextActive);

        if (!finishedBeams.isEmpty()) {
            std::sort(finishedBeams.begin(), finishedBeams.end(),
                      [&](const BeamState& a, const BeamState& b) {
                          return normalizedScore(a) > normalizedScore(b);
                      });
            if (activeBeams.isEmpty())
                break;
            if (finishedBeams.size() >= maxBeams) {
                const double worstFinishedRaw = finishedBeams[maxBeams - 1].logProbSum;
                if (activeBeams.front().logProbSum < worstFinishedRaw - 1.0)
                    break;
            } else if (activeBeams.front().logProbSum < finishedBeams.front().logProbSum - 1.5) {
                break;
            }
        }
    }

    if (finishedBeams.isEmpty())
        finishedBeams = activeBeams;

    std::sort(finishedBeams.begin(), finishedBeams.end(),
              [&](const BeamState& a, const BeamState& b) {
                  return normalizedScore(a) > normalizedScore(b);
              });

    struct ScoredCand {
        QString latex;
        double score = -1e9;
    };

    QVector<ScoredCand> rawBeamCandidates;
    QSet<QString> seenBeamKeys;
    rawBeamCandidates.reserve(finishedBeams.size());
    for (const BeamState& beam : finishedBeams) {
        const QString cleaned = cleanRecognizedLatex(m_impl->tokenizer.decode(beam.tokens, true));
        if (cleaned.isEmpty())
            continue;
        const QString key = visualDedupKey(cleaned);
        if (!seenBeamKeys.contains(key)) {
            seenBeamKeys.insert(key);
            rawBeamCandidates.append(ScoredCand{cleaned, normalizedScore(beam)});
        }
    }

    if (rawBeamCandidates.isEmpty()) {
        return {false, {}, QStringLiteral("No se pudo extraer ninguna fórmula válida."), int(timer.elapsed()), {}};
    }

    // Validar contra MicroTeX: promover el primer candidato válido si el top-1 fallase el parser
    QVector<ScoredCand> validBeamCandidates;
    QVector<ScoredCand> invalidBeamCandidates;
    for (const ScoredCand& cand : rawBeamCandidates) {
        if (validateLatexFormula(cand.latex))
            validBeamCandidates.append(cand);
        else
            invalidBeamCandidates.append(cand);
    }

    QVector<ScoredCand> preferredScored = validBeamCandidates.isEmpty() ? invalidBeamCandidates : validBeamCandidates;

    // Promoción suave basada en correcciones previas del usuario:
    // si una alternativa real del beam está muy cerca en score del top-1 (`<= 1.25`) y el usuario
    // ha corregido ese par confusable al menos 2 veces (p. ej. `\alpha -> a`), se promueve a top-1
    // dejando el original inmediatamente disponible como candidato #2 en la barra.
    if (preferredScored.size() >= 2) {
        const QString& topLatex = preferredScored.front().latex;
        const double topScore = preferredScored.front().score;
        int bestPromoteIdx = -1;
        int bestBias = 1;
        for (int i = 1; i < preferredScored.size(); ++i) {
            if (topScore - preferredScored[i].score > 1.25)
                continue;
            const int bias = userPreferenceScoreForTransition(topLatex, preferredScored[i].latex);
            if (bias > bestBias) {
                bestBias = bias;
                bestPromoteIdx = i;
            }
        }
        if (bestPromoteIdx > 0) {
            const ScoredCand promoted = preferredScored.takeAt(bestPromoteIdx);
            preferredScored.prepend(promoted);
        }
    }

    QStringList preferredBeam;
    preferredBeam.reserve(preferredScored.size());
    for (const ScoredCand& sc : preferredScored)
        preferredBeam.append(sc.latex);

    const QString primaryLatex = preferredBeam.front();
    QStringList candidates = buildConfusableAlternatives(primaryLatex, preferredBeam);

    // Si el usuario corrigió reiteradamente un par griego↔griego (p. ej. `\theta -> \phi` >= 2 veces)
    // y el modelo no tenía confianza abrumadora en top-1, promover esa alternativa a top-1.
    if (candidates.size() >= 2 && !preferredScored.isEmpty()) {
        const int genLen = std::max(1, int(finishedBeams.front().tokens.size()) - 1);
        const double avgLogProb = finishedBeams.front().logProbSum / double(genLen);
        if (avgLogProb < -0.15) {
            for (int i = 1; i < candidates.size(); ++i) {
                if (userPreferenceScoreForTransition(candidates[0], candidates[i]) >= 2
                    && validateLatexFormula(candidates[i])) {
                    const QString promoted = candidates.takeAt(i);
                    candidates.prepend(promoted);
                    break;
                }
            }
        }
    }

    // Filtrar alternativas sintéticas que no validen en MicroTeX (manteniendo siempre candidates[0])
    if (candidates.size() > 1) {
        QStringList filtered;
        filtered.append(candidates.front());
        for (int i = 1; i < candidates.size(); ++i) {
            if (validateLatexFormula(candidates[i]))
                filtered.append(candidates[i]);
        }
        candidates = std::move(filtered);
    }

    return {true, candidates.front(), {}, int(timer.elapsed()), candidates};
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

MathOcrResult MathOcrEngine::recognizeStrokesFast(const QVector<Stroke>& strokes,
                                                  const QSet<QString>& selectedIds) {
    const QImage img = imageForModel(strokes, selectedIds);
    if (img.isNull())
        return {false, {}, QStringLiteral("No hay trazos de tinta seleccionados para reconocer."), 0, {}};
    return recognizeImageInternal(img, true);
}

MathOcrResult MathOcrEngine::recognizeStrokes(const QVector<Stroke>& strokes,
                                              const QSet<QString>& selectedIds) {
    QElapsedTimer totalTimer;
    totalTimer.start();

    QVector<QVector<QSet<QString>>> segmented = segmentStrokesForLargeMath(strokes, selectedIds);
    if (segmented.isEmpty())
        return {false, {}, QStringLiteral("No hay trazos de tinta seleccionados para reconocer."), 0, {}};

    // Con el renglón entero hay contexto: partirlo solo conviene al modelo antiguo.
    loadModel();
    if (m_impl->readsWholeLines) {
        for (QVector<QSet<QString>>& line : segmented) {
            QSet<QString> whole;
            for (const QSet<QString>& chunk : std::as_const(line))
                whole.unite(chunk);
            line = {whole};
        }
    }

    // Caso normal (1 renglón, 1 bloque): camino directo sin sobrecosto
    if (segmented.size() == 1 && segmented[0].size() == 1) {
        const QImage img = imageForModel(strokes, selectedIds);
        if (img.isNull())
            return {false, {}, QStringLiteral("No hay trazos de tinta seleccionados para reconocer."), 0, {}};
        return recognizeImageInternal(img, false);
    }

    // Selección grande (múltiples renglones o ecuación muy ancha): reconocer cada bloque
    // a resolución completa (384x384) en modo rápido y ensamblar el LaTeX final.
    QStringList recognizedLines;
    QString lastErr;
    for (const QVector<QSet<QString>>& lineChunks : segmented) {
        QStringList chunkParts;
        for (const QSet<QString>& chunkIds : lineChunks) {
            const QImage chunkImg = imageForModel(strokes, chunkIds);
            if (chunkImg.isNull())
                continue;
            const MathOcrResult chunkRes = recognizeImageInternal(chunkImg, true);
            if (chunkRes.ok && !chunkRes.latex.trimmed().isEmpty())
                chunkParts.append(chunkRes.latex.trimmed());
            else if (lastErr.isEmpty() && !chunkRes.error.isEmpty())
                lastErr = chunkRes.error;
        }
        const QString joinedLine = cleanRecognizedLatex(chunkParts.join(QLatin1Char(' ')));
        if (!joinedLine.isEmpty())
            recognizedLines.append(joinedLine);
    }

    if (recognizedLines.isEmpty()) {
        // Fallback al reconocimiento de imagen completa si falló el segmentado
        const QImage img = imageForModel(strokes, selectedIds);
        if (!img.isNull())
            return recognizeImageInternal(img, false);
        return {false, {}, lastErr.isEmpty() ? QStringLiteral("No se pudo extraer ninguna fórmula válida.") : lastErr,
                int(totalTimer.elapsed()), {}};
    }

    QString combined;
    const bool hasNestedEnv = std::any_of(recognizedLines.cbegin(), recognizedLines.cend(), [](const QString& l) {
        return l.contains(QLatin1String("\\begin{aligned}")) || l.contains(QLatin1String("\\begin{cases}"));
    });
    if (recognizedLines.size() == 1 || hasNestedEnv) {
        combined = recognizedLines.join(QStringLiteral(" \\\\ "));
    } else {
        combined = QStringLiteral("\\begin{aligned} ")
                   + recognizedLines.join(QStringLiteral(" \\\\ "))
                   + QStringLiteral(" \\end{aligned}");
    }

    if (!validateLatexFormula(combined)) {
        // Si el ensamblado multi-bloque no valida en MicroTeX, intentar la imagen completa.
        const QImage img = imageForModel(strokes, selectedIds);
        if (!img.isNull()) {
            const MathOcrResult fullRes = recognizeImageInternal(img, false);
            if (fullRes.ok)
                return fullRes;
        }
    }

    QStringList candidates = buildConfusableAlternatives(combined, {combined});
    if (candidates.isEmpty())
        candidates.append(combined);
    return {true, candidates.front(), {}, int(totalTimer.elapsed()), candidates};
}

QString MathOcrEngine::cleanRecognizedLatex(const QString& raw) {
    QString s = raw.trimmed();
    if (s.isEmpty())
        return {};

    // Quitar delimitadores exteriores ($$...$$, \[...\], \(...\), $...$)
    for (int pass = 0; pass < 3; ++pass) {
        if (s.startsWith(QLatin1String("$$")) && s.endsWith(QLatin1String("$$")) && s.size() >= 4) {
            s = s.mid(2, s.size() - 4).trimmed();
        } else if (s.startsWith(QLatin1String("\\[")) && s.endsWith(QLatin1String("\\]")) && s.size() >= 4) {
            s = s.mid(2, s.size() - 4).trimmed();
        } else if (s.startsWith(QLatin1String("\\(")) && s.endsWith(QLatin1String("\\)")) && s.size() >= 4) {
            s = s.mid(2, s.size() - 4).trimmed();
        } else if (s.startsWith(u'$') && s.endsWith(u'$') && s.size() >= 2) {
            s = s.mid(1, s.size() - 2).trimmed();
        } else {
            break;
        }
    }

    // Quitar comandos de estilo redundantes (\displaystyle, \textstyle, \scriptstyle, \scriptscriptstyle)
    static const QRegularExpression styleCmdRe(
        QStringLiteral(R"(\\(?:display|text|script|scriptscript)style(?![A-Za-z])\s*)"));
    s.replace(styleCmdRe, QString());

    // Normalizar entornos y comandos no soportados por MicroTeX.
    static const QRegularExpression starredEnvRe(
        QStringLiteral(R"((\\(?:begin|end)\{(?:align|equation|gather|eqnarray))\*\})"));
    s.replace(starredEnvRe, QStringLiteral(R"(\1})"));
    static const QRegularExpression opStarRe(QStringLiteral(R"(\\operatorname\*\s*)"));
    s.replace(opStarRe, QStringLiteral("\\operatorname"));
    static const QRegularExpression tagLabelRe(
        QStringLiteral(R"(\\(?:tag|label)\s*\{[^{}]*\})"));
    s.replace(tagLabelRe, QString());
    static const QRegularExpression noTagRe(
        QStringLiteral(R"(\\(?:notag|nonumber)(?![A-Za-z])\s*)"));
    s.replace(noTagRe, QString());

    // Limpiar \left / \right huérfanos o desbalanceados
    s = cleanOrphanedLeftRight(s);

    // Eliminar artefactos de kerning negativo `\!` que emite pix2text-mfr-1.5
    static const QRegularExpression negSpaceRe(QStringLiteral(R"(\s*\\!\s*)"));
    s.replace(negSpaceRe, QStringLiteral(" "));

    // Quitar scripts redundantes al inicio si el modelo generó ^{expr} sin base
    static const QRegularExpression leadingScriptRe(QStringLiteral(R"(^[\^_]\s*\{\s*([^{}]*?)\s*\})"));
    s.replace(leadingScriptRe, QStringLiteral("\\1"));

    // Eliminar bloques vacíos (^{}, _{}, \text{}, \hat{}, etc.)
    static const QRegularExpression emptyWrapperRe(
        QStringLiteral(R"((?:[\^_]|\\(?:text|mathrm|hat|tilde|bar|vec|acute|grave|breve|overline|dot|ddot|widehat|widetilde))\s*\{\s*\})"));
    for (int i = 0; i < 6; ++i) {
        const QString next = QString(s).replace(emptyWrapperRe, QString());
        if (next == s)
            break;
        s = next;
    }

    // Quitar comandos de espacio al inicio y al final
    static const QRegularExpression leadingSpaceCmdRe(
        QStringLiteral(R"(^(?:\s|\\(?:quad|qquad|,|:|;|enspace|thinspace|!|\s))+)"));
    s.replace(leadingSpaceCmdRe, QString());

    static const QRegularExpression trailingSpaceCmdRe(
        QStringLiteral(R"((?:\s|\\(?:quad|qquad|,|:|;|enspace|thinspace|!|\s))+$)"));
    s.replace(trailingSpaceCmdRe, QString());

    // Normalizar espacios alrededor de ^, _ y llaves {}
    static const QRegularExpression scriptSpaceRe(QStringLiteral(R"(\s*([\^_])\s*)"));
    s.replace(scriptSpaceRe, QStringLiteral("\\1"));

    static const QRegularExpression openBraceSpaceRe(QStringLiteral(R"(\{\s+)"));
    s.replace(openBraceSpaceRe, QStringLiteral("{"));

    static const QRegularExpression closeBraceSpaceRe(QStringLiteral(R"(\s+\})"));
    s.replace(closeBraceSpaceRe, QStringLiteral("}"));

    static const QRegularExpression adjacentBracesRe(QStringLiteral(R"(\}\s+\{)"));
    s.replace(adjacentBracesRe, QStringLiteral("}{"));

    // Quitar espacios tras \comando cuando NO le sigue una letra ni dígito (mantiene `\alpha x` y `2 \times 3`, limpia `\frac {a}{b}` -> `\frac{a}{b}`)
    static const QRegularExpression cmdSpaceRe(QStringLiteral(R"((\\[a-zA-Z]+)\s+(?![a-zA-Z0-9]))"));
    s.replace(cmdSpaceRe, QStringLiteral("\\1"));

    // Balancear llaves `{` abiertas simples que quedaron sin cerrar al final
    s = balanceClosingBraces(s);

    // Colapsar espacios múltiples
    static const QRegularExpression multiSpaceRe(QStringLiteral(R"(\s+)"));
    s.replace(multiSpaceRe, QStringLiteral(" "));

    return s.trimmed();
}

QStringList MathOcrEngine::buildConfusableAlternatives(const QString& latex,
                                                       const QStringList& beamCandidates) {
    const QString primary = cleanRecognizedLatex(latex);
    if (primary.isEmpty())
        return {};

    const QString primaryKey = visualDedupKey(primary);

    QStringList beamClean;
    QStringList beamNoisy;
    QSet<QString> seenExtraKeys;
    seenExtraKeys.insert(primaryKey);
    for (const QString& rawCand : beamCandidates) {
        const QString c = cleanRecognizedLatex(rawCand);
        if (c.isEmpty())
            continue;
        const QString key = visualDedupKey(c);
        if (seenExtraKeys.contains(key))
            continue;
        seenExtraKeys.insert(key);
        if (isNoisyAlternative(c, primary))
            beamNoisy.append(c);
        else
            beamClean.append(c);
    }

    // Generar alternativas confusables (incluyendo corrección combinada de múltiples griegos)
    // y puntuarlas usando prioridad natural + sesgo aprendido del usuario.
    struct ConfCand {
        QString latex;
        int priority = 0; // mayor es mejor
        int order = 0;
    };
    QVector<ConfCand> confList;
    QSet<QString> seenConfKeys;
    seenConfKeys.insert(primaryKey);
    int orderIdx = 0;

    // 1) Corrección combinada si hay >= 2 griegos confusables (p. ej. `\alpha^{\eta}` -> `a^{n}`)
    const QString combined = replaceAllGreekConfusables(primary);
    if (!combined.isEmpty()) {
        const QString key = visualDedupKey(combined);
        if (!seenConfKeys.contains(key)) {
            seenConfKeys.insert(key);
            const int userBias = userPreferenceScoreForTransition(primary, combined);
            confList.append(ConfCand{combined, 30 + userBias * 10, orderIdx++});
        }
    }

    // 2) Reglas individuales
    for (const ConfusableRule& rule : kConfusableRules) {
        const QString alt = replaceLatexTokenSafely(primary,
                                                    QString::fromLatin1(rule.from),
                                                    rule.fromIsCmd,
                                                    QString::fromLatin1(rule.to),
                                                    rule.toIsCmd);
        if (alt.isEmpty())
            continue;
        const QString key = visualDedupKey(alt);
        if (seenConfKeys.contains(key))
            continue;
        seenConfKeys.insert(key);
        const int basePri = (rule.fromIsCmd && rule.toIsCmd)
            ? 26
            : ((rule.fromIsCmd && !rule.toIsCmd) ? 20 : 10);
        const int userBias = confusableUserBias(QString::fromLatin1(rule.from), QString::fromLatin1(rule.to));
        confList.append(ConfCand{alt, basePri + userBias * 10, orderIdx++});
    }

    std::stable_sort(confList.begin(), confList.end(),
                     [](const ConfCand& a, const ConfCand& b) {
                         if (a.priority != b.priority)
                             return a.priority > b.priority;
                         return a.order < b.order;
                     });

    QStringList confusables;
    confusables.reserve(confList.size());
    for (const ConfCand& cc : confList)
        confusables.append(cc.latex);

    QStringList out;
    QSet<QString> seenOutKeys;
    out.reserve(kMaxCandidates);
    out.append(primary);
    seenOutKeys.insert(primaryKey);

    auto tryAdd = [&](const QString& cand) {
        if (out.size() >= kMaxCandidates || cand.isEmpty())
            return;
        const QString key = visualDedupKey(cand);
        if (!seenOutKeys.contains(key)) {
            seenOutKeys.insert(key);
            out.append(cand);
        }
    };

    // Si hay una alternativa confusable respaldada por preferencia aprendida del usuario
    // o por corrección combinada/griego->latino de alta prioridad, mostrarla enseguida.
    const bool hasStrongConfusable = !confList.isEmpty() && confList.front().priority >= 25;
    if (hasStrongConfusable)
        tryAdd(confusables.front());

    // 1) Mejor candidato #2 limpio del beam search
    if (!beamClean.isEmpty())
        tryAdd(beamClean.front());

    // 2) Alternativa confusable principal (p. ej. `\alpha^{n}` <-> `a^{n}`)
    if (!confusables.isEmpty())
        tryAdd(confusables.front());

    // 3) Resto de candidatos limpios del beam search
    for (int i = 1; i < beamClean.size() && out.size() < kMaxCandidates; ++i)
        tryAdd(beamClean[i]);

    // 4) Resto de alternativas confusables
    for (int i = 1; i < confusables.size() && out.size() < kMaxCandidates; ++i)
        tryAdd(confusables[i]);

    // 5) Solo como último recurso si aún sobran huecos, no incluir ruido como `\dagger`/`\bot`
    //    salvo que no haya ninguna otra alternativa en absoluto.
    if (out.size() == 1 && !beamNoisy.isEmpty())
        tryAdd(beamNoisy.front());

    return out;
}

void MathOcrEngine::recordUserCorrection(const QString& fromLatex, const QString& toLatex) {
    const QString fromClean = cleanRecognizedLatex(fromLatex);
    const QString toClean = cleanRecognizedLatex(toLatex);
    const QString fromKey = visualDedupKey(fromClean);
    const QString toKey = visualDedupKey(toClean);
    if (fromKey.isEmpty() || toKey.isEmpty() || fromKey == toKey)
        return;

    auto bumpRule = [](const QString& fromTok, const QString& toTok) {
        auto s = appSettings();
        const QString fwdKey = biasSettingsKey(fromTok, toTok);
        const QString revKey = biasSettingsKey(toTok, fromTok);
        const int fwd = std::clamp(s->value(fwdKey, 0).toInt() + 1, -4, 4);
        const int rev = std::clamp(s->value(revKey, 0).toInt() - 1, -4, 4);
        s->setValue(fwdKey, fwd);
        s->setValue(revKey, rev);
    };

    bool matchedSingle = false;
    for (const ConfusableRule& rule : kConfusableRules) {
        const QString fromTok = QString::fromLatin1(rule.from);
        const QString toTok = QString::fromLatin1(rule.to);
        const QString alt = replaceLatexTokenSafely(fromClean, fromTok, rule.fromIsCmd, toTok, rule.toIsCmd);
        if (!alt.isEmpty() && visualDedupKey(alt) == toKey) {
            bumpRule(fromTok, toTok);
            matchedSingle = true;
            break;
        }
    }

    // También aprender correcciones combinadas (p. ej. `\alpha^{\eta}` -> `a^{n}`)
    if (!matchedSingle) {
        const QString combined = replaceAllGreekConfusables(fromClean);
        if (!combined.isEmpty() && visualDedupKey(combined) == toKey) {
            for (const ConfusableRule& rule : kConfusableRules) {
                if (!rule.fromIsCmd || rule.toIsCmd || std::strcmp(rule.from, "\\times") == 0)
                    continue;
                const QString fromTok = QString::fromLatin1(rule.from);
                const QString toTok = QString::fromLatin1(rule.to);
                if (fromClean.contains(fromTok))
                    bumpRule(fromTok, toTok);
            }
        }
    }
}

int MathOcrEngine::confusableUserBias(const QString& fromToken, const QString& toToken) {
    if (fromToken.isEmpty() || toToken.isEmpty())
        return 0;
    auto s = appSettings();
    return std::clamp(s->value(biasSettingsKey(fromToken, toToken), 0).toInt(), -4, 4);
}

} // namespace finily
